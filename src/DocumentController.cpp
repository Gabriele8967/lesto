#include "DocumentController.h"

#include "LanguageProfile.h"
#include "LatexEditor.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QSaveFile>
#include <QStringDecoder>
#include <QStringEncoder>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <sys/stat.h>

namespace {

// Tabella Windows-1252 per i byte 0x80..0x9F (zero dipendenza ICU, round-trip senza perdita).
constexpr char16_t kWin1252Extra[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

QString decodeWin1252(const QByteArray &raw)
{
    QString out;
    out.reserve(raw.size());
    for (unsigned char b : raw) {
        if (b >= 0x80 && b <= 0x9F)
            out.append(QChar(kWin1252Extra[b - 0x80]));
        else
            out.append(QChar(b));
    }
    return out;
}

QByteArray encodeWin1252(const QString &text, bool *lossyOut)
{
    QByteArray out;
    out.reserve(text.size());
    bool lossy = false;
    for (QChar ch : text) {
        const char16_t u = ch.unicode();
        if (u < 0x80 || (u >= 0xA0 && u <= 0xFF)) {
            out.append(char(u));
            continue;
        }
        bool found = false;
        for (int i = 0; i < 32; ++i) {
            if (kWin1252Extra[i] == u) {
                out.append(char(0x80 + i));
                found = true;
                break;
            }
        }
        if (!found) {
            lossy = true;
            out.append('?');
        }
    }
    if (lossyOut)
        *lossyOut = lossy;
    return out;
}

EolStyle detectEolFromText(const QString &s)
{
    int crlf = 0, lf = 0, cr = 0;
    const int n = s.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = s.at(i);
        if (c == '\r') {
            if (i + 1 < n && s.at(i + 1) == '\n') {
                ++crlf;
                ++i;
            } else {
                ++cr;
            }
        } else if (c == '\n') {
            ++lf;
        }
    }
    const int kinds = (crlf > 0 ? 1 : 0) + (lf > 0 ? 1 : 0) + (cr > 0 ? 1 : 0);
    if (kinds > 1)
        return EolStyle::Mixed;
    if (crlf > 0)
        return EolStyle::CRLF;
    if (cr > 0)
        return EolStyle::CR;
    return EolStyle::LF;
}

QString normalizeEolToLf(const QString &s)
{
    QString out;
    out.reserve(s.size());
    const int n = s.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = s.at(i);
        if (c == '\r') {
            if (i + 1 < n && s.at(i + 1) == '\n')
                ++i;
            out.append('\n');
        } else {
            out.append(c);
        }
    }
    return out;
}

QString applyEolStyle(const QString &s, EolStyle eol)
{
    if (eol == EolStyle::Mixed)
        return s;
    const QString lf = normalizeEolToLf(s);
    if (eol == EolStyle::LF)
        return lf;
    QString out;
    out.reserve(lf.size() + lf.size() / 16);
    for (QChar c : lf) {
        if (c == '\n') {
            if (eol == EolStyle::CRLF)
                out.append(QStringLiteral("\r\n"));
            else
                out.append('\r');
        } else {
            out.append(c);
        }
    }
    return out;
}

} // namespace

// ------------------------------------------------------------------ DiskVersion

bool DiskVersion::readFromFile(const QString &absPath, DiskVersion &out, QString *errorOut)
{
    out = DiskVersion{};
    struct stat st {};
    const QByteArray localPath = QFile::encodeName(absPath);
    if (::stat(localPath.constData(), &st) != 0) {
        if (errorOut)
            *errorOut = QStringLiteral("Impossibile leggere i metadati di %1").arg(absPath);
        return false;
    }
    QFile f(absPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("Impossibile leggere %1: %2").arg(absPath, f.errorString());
        return false;
    }
    const QByteArray raw = f.readAll();
    if (f.error() != QFile::NoError) {
        if (errorOut)
            *errorOut = QStringLiteral("Errore durante la lettura di %1: %2").arg(absPath, f.errorString());
        return false;
    }
    out.dev = quint64(st.st_dev);
    out.ino = quint64(st.st_ino);
    out.size = qint64(raw.size());
    out.mtimeNs = qint64(st.st_mtim.tv_sec) * 1000000000LL + qint64(st.st_mtim.tv_nsec);
    out.sha256 = QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex();
    out.rawBytes = raw;
    return true;
}

// ------------------------------------------------------------------ Codec statici

DecodedText DocumentController::decodeBytes(const QByteArray &raw, std::optional<TextEncoding> forcedEncoding)
{
    DecodedText res;
    QByteArray payload = raw;

    if (!forcedEncoding.has_value()) {
        if (payload.startsWith("\xEF\xBB\xBF")) {
            res.encoding = TextEncoding::Utf8;
            res.hasBom = true;
            payload.remove(0, 3);
        } else if (payload.size() >= 2 && static_cast<unsigned char>(payload[0]) == 0xFF &&
                   static_cast<unsigned char>(payload[1]) == 0xFE) {
            res.encoding = TextEncoding::Utf16LE;
            res.hasBom = true;
            payload.remove(0, 2);
        } else if (payload.size() >= 2 && static_cast<unsigned char>(payload[0]) == 0xFE &&
                   static_cast<unsigned char>(payload[1]) == 0xFF) {
            res.encoding = TextEncoding::Utf16BE;
            res.hasBom = true;
            payload.remove(0, 2);
        } else {
            res.encoding = TextEncoding::Utf8;
            res.hasBom = false;
        }
    } else {
        res.encoding = *forcedEncoding;
        if (res.encoding == TextEncoding::Utf8 && payload.startsWith("\xEF\xBB\xBF")) {
            res.hasBom = true;
            payload.remove(0, 3);
        } else if (res.encoding == TextEncoding::Utf16LE && payload.size() >= 2 &&
                   static_cast<unsigned char>(payload[0]) == 0xFF && static_cast<unsigned char>(payload[1]) == 0xFE) {
            res.hasBom = true;
            payload.remove(0, 2);
        } else if (res.encoding == TextEncoding::Utf16BE && payload.size() >= 2 &&
                   static_cast<unsigned char>(payload[0]) == 0xFE && static_cast<unsigned char>(payload[1]) == 0xFF) {
            res.hasBom = true;
            payload.remove(0, 2);
        }
    }

    switch (res.encoding) {
    case TextEncoding::Utf8: {
        QStringDecoder dec(QStringDecoder::Utf8);
        res.text = dec(payload);
        res.lossy = dec.hasError();
        break;
    }
    case TextEncoding::Utf16LE: {
        QStringDecoder dec(QStringDecoder::Utf16LE);
        res.text = dec(payload);
        res.lossy = dec.hasError() || ((payload.size() % 2) != 0);
        break;
    }
    case TextEncoding::Utf16BE: {
        QStringDecoder dec(QStringDecoder::Utf16BE);
        res.text = dec(payload);
        res.lossy = dec.hasError() || ((payload.size() % 2) != 0);
        break;
    }
    case TextEncoding::Windows1252:
        res.text = decodeWin1252(payload);
        res.lossy = false;
        break;
    case TextEncoding::Latin1:
        res.text = QString::fromLatin1(payload);
        res.lossy = false;
        break;
    }

    res.eol = detectEolFromText(res.text);
    return res;
}

QByteArray DocumentController::encodeText(const QString &text,
                                          TextEncoding encoding,
                                          bool hasBom,
                                          EolStyle eol,
                                          bool *lossyOut)
{
    if (lossyOut)
        *lossyOut = false;
    const QString withEol = applyEolStyle(text, eol);
    QByteArray out;
    switch (encoding) {
    case TextEncoding::Utf8:
        if (hasBom)
            out.append("\xEF\xBB\xBF", 3);
        out.append(withEol.toUtf8());
        break;
    case TextEncoding::Utf16LE: {
        if (hasBom)
            out.append("\xFF\xFE", 2);
        QStringEncoder enc(QStringEncoder::Utf16LE);
        out.append(enc(withEol));
        if (lossyOut)
            *lossyOut = enc.hasError();
        break;
    }
    case TextEncoding::Utf16BE: {
        if (hasBom)
            out.append("\xFE\xFF", 2);
        QStringEncoder enc(QStringEncoder::Utf16BE);
        out.append(enc(withEol));
        if (lossyOut)
            *lossyOut = enc.hasError();
        break;
    }
    case TextEncoding::Windows1252:
        out = encodeWin1252(withEol, lossyOut);
        break;
    case TextEncoding::Latin1: {
        bool lossy = false;
        out.reserve(withEol.size());
        for (QChar ch : withEol) {
            if (ch.unicode() <= 0xFF)
                out.append(char(ch.unicode()));
            else {
                lossy = true;
                out.append('?');
            }
        }
        if (lossyOut)
            *lossyOut = lossy;
        break;
    }
    }
    return out;
}

QString DocumentController::encodingLabel(TextEncoding enc, bool hasBom)
{
    switch (enc) {
    case TextEncoding::Utf8: return hasBom ? QStringLiteral("UTF-8 BOM") : QStringLiteral("UTF-8");
    case TextEncoding::Utf16LE: return QStringLiteral("UTF-16 LE");
    case TextEncoding::Utf16BE: return QStringLiteral("UTF-16 BE");
    case TextEncoding::Windows1252: return QStringLiteral("Windows-1252");
    case TextEncoding::Latin1: return QStringLiteral("ISO-8859-1");
    }
    return QStringLiteral("UTF-8");
}

QString DocumentController::eolLabel(EolStyle eol)
{
    switch (eol) {
    case EolStyle::LF: return QStringLiteral("LF");
    case EolStyle::CRLF: return QStringLiteral("CRLF");
    case EolStyle::CR: return QStringLiteral("CR");
    case EolStyle::Mixed: return QStringLiteral("Misto");
    }
    return QStringLiteral("LF");
}

QString DocumentController::appendDefaultExtensionIfMissing(const QString &path, const QString &languageId)
{
    if (path.isEmpty())
        return path;
    if (!QFileInfo(path).suffix().isEmpty())
        return path;
    if (const LanguageProfile *p = LanguageRegistry::instance().findById(languageId)) {
        if (!p->defaultExtension.isEmpty())
            return path + p->defaultExtension;
    }
    return path;
}

// ------------------------------------------------------------------ DocumentController

DocumentController::DocumentController(QString instanceId, QObject *parent)
    : QObject(parent), m_instanceId(std::move(instanceId))
{
    m_ioPool.setMaxThreadCount(2);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &DocumentController::onDiskFileChanged);
}

DocumentController::~DocumentController()
{
    m_ioPool.waitForDone();
    qDeleteAll(m_records);
    m_records.clear();
    m_widgetToId.clear();
    m_order.clear();
}

QString DocumentController::canonicalizePath(const QString &path) const
{
    if (path.isEmpty())
        return {};
    const QFileInfo fi(path);
    const QString canon = fi.canonicalFilePath();
    return canon.isEmpty() ? fi.absoluteFilePath() : canon;
}

DocumentId DocumentController::newUntitled(ProjectId owner, const QString &langId, bool insertTemplate)
{
    auto *rec = new DocumentRecord;
    rec->id = m_nextId++;
    rec->ownerProjectId = owner;
    rec->draftId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    rec->languageId = langId.isEmpty() ? QStringLiteral("text") : langId;
    rec->userChoseLanguage = (!langId.isEmpty() && langId != QLatin1String("text"));
    rec->loadState = LoadState::Ready;
    rec->editor = new LatexEditor;
    rec->editor->setLanguage(rec->languageId);
    rec->editor->setReadOnly(false);

    if (insertTemplate) {
        if (const LanguageProfile *p = LanguageRegistry::instance().findById(rec->languageId)) {
            if (!p->templateCode.isEmpty()) {
                rec->editor->setText(p->templateCode);
                rec->editor->setModified(true);
            }
        }
    }

    m_records.insert(rec->id, rec);
    m_widgetToId.insert(rec->editor, rec->id);
    m_order.push_back(rec->id);
    emit documentCreated(rec->id, rec->editor);
    return rec->id;
}

DocumentId DocumentController::openFile(ProjectId owner,
                                        const QString &path,
                                        const QString &projectDirForDetect,
                                        bool preview,
                                        const QVector<RecoveredDraft> &matchingDrafts,
                                        int targetLine,
                                        int targetCol)
{
    const QString canon = canonicalizePath(path);
    if (canon.isEmpty())
        return 0;

    if (const DocumentId existing = findByCanonicalPath(canon); existing != 0) {
        if (DocumentRecord *rec = record(existing)) {
            if (!preview)
                rec->isPreview = false;
            if (!matchingDrafts.isEmpty() && !rec->hasRecoveredDraft)
                applyRecoveredDraft(existing, matchingDrafts.first());
        }
        return existing;
    }

    auto *rec = new DocumentRecord;
    rec->id = m_nextId++;
    rec->ownerProjectId = owner;
    rec->canonicalPath = canon;
    rec->draftId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    rec->isPreview = preview;
    rec->loadState = LoadState::Loading;
    rec->loadGen = 1;
    rec->editor = new LatexEditor;
    // I2: durante Loading l'editor è protetto in sola lettura!
    rec->editor->setReadOnly(true);

    const LanguageProfile *initialProf = LanguageRegistry::instance().detectForFile(canon);
    rec->languageId = initialProf ? initialProf->id : QStringLiteral("text");
    rec->editor->setLanguage(rec->languageId);

    m_records.insert(rec->id, rec);
    m_widgetToId.insert(rec->editor, rec->id);
    m_order.push_back(rec->id);
    emit documentCreated(rec->id, rec->editor);

    // I3: se c'è già una bozza recuperabile per questo percorso, applicala subito con precedenza sul disco!
    if (!matchingDrafts.isEmpty())
        applyRecoveredDraft(rec->id, matchingDrafts.first());

    struct AsyncReadOut {
        bool readOk = false;
        QString readError;
        DiskVersion disk;
        DecodedText decoded;
        QString detectedLangId;
        IndentStyle indentStyle;
    };

    const DocumentId docId = rec->id;
    const quint64 gen = rec->loadGen;
    auto *watcher = new QFutureWatcher<AsyncReadOut>(this);
    connect(watcher, &QFutureWatcher<AsyncReadOut>::finished, this,
            [this, watcher, docId, gen, canon, targetLine, targetCol] {
        watcher->deleteLater();
        DocumentRecord *r = record(docId);
        if (!r || !r->editor || r->loadGen != gen || r->canonicalPath != canon)
            return;

        const AsyncReadOut out = watcher->result();

        if (!out.readOk) {
            // I2 (#3): lettura fallita -> LoadFailed + readOnly, MAI documento vuoto salvabile!
            if (!r->hasRecoveredDraft) {
                r->loadState = LoadState::LoadFailed;
                r->editor->setReadOnly(true);
                emit documentLoadFailed(docId, out.readError);
            }
            return;
        }

        // Popola sempre la versione su disco per rilevamento conflitti futuri
        r->diskVersion = out.disk;
        r->encoding = out.decoded.encoding;
        r->hasBom = out.decoded.hasBom;
        r->eol = out.decoded.eol;
        r->decodeLossy = out.decoded.lossy;

        if (!out.detectedLangId.isEmpty() && out.detectedLangId != r->languageId && !r->userChoseLanguage) {
            r->languageId = out.detectedLangId;
            r->editor->setLanguage(r->languageId);
        }
        r->editor->setIndentStyle(out.indentStyle);

        // I3 (#1): se esiste una bozza recuperata, NON sovrascrivere MAI il testo dell'editor!
        if (r->hasRecoveredDraft) {
            watchFile(canon);
            if (!r->draftBaseDiskSha256.isEmpty() && r->draftBaseDiskSha256 != r->diskVersion.sha256) {
                r->externalConflict = true;
                emit documentConflict(docId, r->diskVersion);
            }
            emit documentReady(docId, targetLine, targetCol);
            return;
        }

        if (out.decoded.lossy) {
            // I4 (#8): byte non UTF-8 validi -> resta readOnly e avvisa l'utente per scegliere la codifica!
            r->loadState = LoadState::Ready;
            r->editor->setText(normalizeEolToLf(out.decoded.text));
            r->editor->setModified(false);
            r->editor->setReadOnly(true);
            watchFile(canon);
            emit documentDecodeIssue(
                docId, tr("Il file contiene byte non validi in UTF-8. Scegli una codifica (es. Windows-1252) prima di modificare."));
            emit documentReady(docId, targetLine, targetCol);
            return;
        }

        const QString display = (out.decoded.eol == EolStyle::Mixed) ? out.decoded.text : normalizeEolToLf(out.decoded.text);
        r->editor->setReadOnly(false);
        r->editor->setText(display);
        r->editor->setModified(false);
        if (targetLine > 0)
            r->editor->goToLine(targetLine, targetCol);
        else
            r->editor->setCursorPosition(0, 0);
        r->loadState = LoadState::Ready;
        watchFile(canon);
        emit documentReady(docId, targetLine, targetCol);
    });

    watcher->setFuture(QtConcurrent::run(&m_ioPool, [canon, projectDirForDetect]() -> AsyncReadOut {
        AsyncReadOut out;
        out.readOk = DiskVersion::readFromFile(canon, out.disk, &out.readError);
        if (!out.readOk)
            return out;
        out.decoded = decodeBytes(out.disk.rawBytes);
        out.detectedLangId = LanguageDetector::detectForFile(canon, out.disk.rawBytes, projectDirForDetect);
        const LanguageProfile *p = LanguageRegistry::instance().findById(out.detectedLangId);
        out.indentStyle = LanguageDetector::detectIndentStyle(canon, out.disk.rawBytes, p);
        return out;
    }));

    return rec->id;
}

DocumentId DocumentController::openStandaloneDraft(ProjectId owner, const RecoveredDraft &draft, bool conflictCopy)
{
    auto *rec = new DocumentRecord;
    rec->id = m_nextId++;
    rec->ownerProjectId = owner;
    rec->canonicalPath = conflictCopy ? QString() : canonicalizePath(draft.filePath);
    rec->draftId = draft.draftId.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : draft.draftId;
    rec->originInstanceId = draft.instanceId;
    rec->languageId = draft.languageId.isEmpty() ? QStringLiteral("text") : draft.languageId;
    rec->hasRecoveredDraft = true;
    rec->loadState = LoadState::Ready;
    rec->editor = new LatexEditor;
    rec->editor->setLanguage(rec->languageId);
    rec->editor->setReadOnly(false);
    rec->editor->setText(QString::fromUtf8(draft.content));
    rec->editor->setModified(true);
    rec->editor->setCursorPosition(qMax(0, draft.cursorLine), qMax(0, draft.cursorCol));

    m_records.insert(rec->id, rec);
    m_widgetToId.insert(rec->editor, rec->id);
    m_order.push_back(rec->id);
    emit documentCreated(rec->id, rec->editor);
    return rec->id;
}

bool DocumentController::applyRecoveredDraft(DocumentId id, const RecoveredDraft &draft)
{
    DocumentRecord *r = record(id);
    if (!r || !r->editor)
        return false;
    r->draftId = draft.draftId.isEmpty() ? r->draftId : draft.draftId;
    r->originInstanceId = draft.instanceId;
    r->hasRecoveredDraft = true;
    r->decodeLossy = false;
    r->loadState = LoadState::Ready;
    if (!draft.languageId.isEmpty() && draft.languageId != r->languageId) {
        r->languageId = draft.languageId;
        r->editor->setLanguage(r->languageId);
    }
    r->editor->setReadOnly(false);
    r->editor->setText(QString::fromUtf8(draft.content));
    r->editor->setModified(true);
    r->editor->setCursorPosition(qMax(0, draft.cursorLine), qMax(0, draft.cursorCol));
    return true;
}

DocumentRecord *DocumentController::record(DocumentId id)
{
    return m_records.value(id, nullptr);
}

const DocumentRecord *DocumentController::record(DocumentId id) const
{
    return m_records.value(id, nullptr);
}

DocumentId DocumentController::idForWidget(const QWidget *w) const
{
    return m_widgetToId.value(w, 0);
}

DocumentId DocumentController::findByCanonicalPath(const QString &path) const
{
    const QString canon = canonicalizePath(path);
    if (canon.isEmpty())
        return 0;
    for (DocumentId id : m_order) {
        const DocumentRecord *r = m_records.value(id);
        if (r && !r->canonicalPath.isEmpty() && r->canonicalPath == canon)
            return id;
    }
    return 0;
}

DocumentId DocumentController::findPreviewDocument() const
{
    for (DocumentId id : m_order) {
        const DocumentRecord *r = m_records.value(id);
        if (r && r->isPreview)
            return id;
    }
    return 0;
}

QVector<DocumentId> DocumentController::allDocumentIds() const
{
    return m_order;
}

QVector<DocumentId> DocumentController::documentsForProject(ProjectId projectId) const
{
    QVector<DocumentId> out;
    for (DocumentId id : m_order) {
        const DocumentRecord *r = m_records.value(id);
        if (r && r->ownerProjectId == projectId)
            out.push_back(id);
    }
    return out;
}

DocumentController::SaveResult DocumentController::save(DocumentId id,
                                                        const QString &explicitTargetPath,
                                                        std::optional<DiskVersion> confirmedDiskOverwrite,
                                                        bool allowOverwriteNewPath)
{
    SaveResult res;
    DocumentRecord *r = record(id);
    if (!r || !r->editor) {
        res.error = tr("Documento non trovato.");
        return res;
    }

    // I2 (#3): vieta salvataggio prima del completamento lettura o su lettura fallita
    if (r->loadState != LoadState::Ready) {
        res.error = tr("Il file non è stato caricato correttamente: salvataggio bloccato per sicurezza.");
        return res;
    }

    // I4 (#8): vieta salvataggio se la decodifica aveva byte invalidi
    if (r->decodeLossy) {
        res.needsEncodingChoice = true;
        res.error = tr("Codifica con perdita di caratteri: scegli prima una codifica compatibile (es. Windows-1252).");
        return res;
    }

    QString targetPath = explicitTargetPath.isEmpty() ? r->canonicalPath : explicitTargetPath;
    if (targetPath.isEmpty()) {
        res.error = tr("Percorso di destinazione mancante.");
        return res;
    }
    const bool isNewOrDifferentTarget =
        r->canonicalPath.isEmpty() || canonicalizePath(targetPath) != r->canonicalPath;

    // I5 (#2): se il percorso finale (con estensione) è nuovo/diverso ed esiste già, conferma esplicita!
    if (isNewOrDifferentTarget && QFileInfo::exists(targetPath) && !allowOverwriteNewPath) {
        res.needsOverwriteConfirm = true;
        res.finalTargetPath = targetPath;
        return res;
    }

    // I5 (#11): verifica atomica DiskVersion esatta prima di sovrascrivere un file esistente!
    if (!isNewOrDifferentTarget && QFileInfo::exists(targetPath)) {
        DiskVersion curDisk;
        QString readErr;
        if (DiskVersion::readFromFile(targetPath, curDisk, &readErr)) {
            const bool changedSinceLoad = r->diskVersion.valid() && !curDisk.sameContentAndStat(r->diskVersion);
            const bool matchesConfirmed =
                confirmedDiskOverwrite.has_value() && curDisk.sameContentAndStat(*confirmedDiskOverwrite);
            if ((changedSinceLoad || r->externalConflict) && !matchesConfirmed) {
                r->externalConflict = true;
                res.needsConflictPrompt = true;
                res.latestDisk = curDisk;
                res.finalTargetPath = targetPath;
                return res;
            }
        }
    }

    bool encLossy = false;
    const QByteArray encoded = encodeText(r->editor->text(), r->encoding, r->hasBom, r->eol, &encLossy);
    if (encLossy) {
        res.needsEncodingChoice = true;
        res.error = tr("Alcuni caratteri non possono essere salvati in %1.").arg(encodingLabel(r->encoding, r->hasBom));
        return res;
    }

    const QString oldCanon = r->canonicalPath;
    unwatchFile(oldCanon);

    QSaveFile out(targetPath);
    if (!out.open(QIODevice::WriteOnly) || out.write(encoded) != encoded.size() || !out.commit()) {
        res.error = tr("Impossibile salvare %1: %2").arg(targetPath, out.errorString());
        if (!oldCanon.isEmpty())
            watchFile(oldCanon);
        return res;
    }

    const QString newCanon = canonicalizePath(targetPath);
    r->canonicalPath = newCanon;
    r->isPreview = false;
    r->externalConflict = false;
    r->hasRecoveredDraft = false;
    r->draftBaseDiskSha256.clear();
    r->firstDirtyMs = 0;

    DiskVersion writtenDisk;
    if (DiskVersion::readFromFile(newCanon, writtenDisk))
        r->diskVersion = writtenDisk;

    r->editor->setModified(false);
    SessionManager::removeDraft(r->draftId, m_instanceId);
    watchFile(newCanon);

    res.ok = true;
    res.finalTargetPath = newCanon;
    emit documentSaved(id, newCanon);
    return res;
}

bool DocumentController::reloadFromDisk(DocumentId id)
{
    DocumentRecord *r = record(id);
    if (!r || !r->editor || r->canonicalPath.isEmpty())
        return false;
    DiskVersion disk;
    QString err;
    if (!DiskVersion::readFromFile(r->canonicalPath, disk, &err)) {
        emit documentLoadFailed(id, err);
        return false;
    }
    const DecodedText dec = decodeBytes(disk.rawBytes, r->decodeLossy ? std::nullopt : std::optional<TextEncoding>(r->encoding));
    r->diskVersion = disk;
    r->encoding = dec.encoding;
    r->hasBom = dec.hasBom;
    r->eol = dec.eol;
    r->decodeLossy = dec.lossy;
    r->externalConflict = false;
    r->hasRecoveredDraft = false;
    r->loadState = LoadState::Ready;
    const QString display = (dec.eol == EolStyle::Mixed) ? dec.text : normalizeEolToLf(dec.text);
    r->editor->setReadOnly(dec.lossy);
    r->editor->setText(display);
    r->editor->setModified(false);
    return true;
}

bool DocumentController::reopenWithEncoding(DocumentId id, TextEncoding enc)
{
    DocumentRecord *r = record(id);
    if (!r || !r->editor || r->canonicalPath.isEmpty())
        return false;
    DiskVersion disk = r->diskVersion;
    if (!disk.valid()) {
        if (!DiskVersion::readFromFile(r->canonicalPath, disk))
            return false;
    }
    const DecodedText dec = decodeBytes(disk.rawBytes, enc);
    r->diskVersion = disk;
    r->encoding = dec.encoding;
    r->hasBom = dec.hasBom;
    r->eol = dec.eol;
    r->decodeLossy = dec.lossy;
    r->loadState = LoadState::Ready;
    const QString display = (dec.eol == EolStyle::Mixed) ? dec.text : normalizeEolToLf(dec.text);
    r->editor->setReadOnly(dec.lossy);
    r->editor->setText(display);
    r->editor->setModified(false);
    return !dec.lossy;
}

void DocumentController::onPathRenamed(const QString &oldPath, const QString &newPath)
{
    const QString oldClean = QFileInfo(oldPath).absoluteFilePath();
    const QString newClean = QFileInfo(newPath).absoluteFilePath();
    for (DocumentId id : m_order) {
        DocumentRecord *r = m_records.value(id);
        if (!r || r->canonicalPath.isEmpty())
            continue;
        QString updated;
        if (r->canonicalPath == oldClean) {
            updated = canonicalizePath(newClean);
        } else if (r->canonicalPath.startsWith(oldClean + '/')) {
            updated = canonicalizePath(newClean + r->canonicalPath.mid(oldClean.size()));
        }
        if (!updated.isEmpty() && updated != r->canonicalPath) {
            const QString prev = r->canonicalPath;
            unwatchFile(prev);
            r->canonicalPath = updated;
            watchFile(updated);
            emit documentRenamed(id, prev, updated);
        }
    }
}

void DocumentController::onPathDeleted(const QString &absPath)
{
    unwatchFile(absPath);
}

void DocumentController::closeDocument(DocumentId id, bool discardDraft)
{
    DocumentRecord *r = m_records.take(id);
    if (!r)
        return;
    m_order.removeAll(id);
    if (r->editor)
        m_widgetToId.remove(r->editor);
    const QString oldPath = r->canonicalPath;
    const ProjectId owner = r->ownerProjectId;
    unwatchFile(oldPath);
    if (discardDraft && !r->draftId.isEmpty())
        SessionManager::removeDraft(r->draftId, m_instanceId);
    delete r;
    emit documentClosed(id, oldPath, owner);
}

void DocumentController::watchFile(const QString &absPath)
{
    if (!absPath.isEmpty() && QFileInfo::exists(absPath) && !m_watcher.files().contains(absPath))
        m_watcher.addPath(absPath);
}

void DocumentController::unwatchFile(const QString &absPath)
{
    if (!absPath.isEmpty() && m_watcher.files().contains(absPath))
        m_watcher.removePath(absPath);
}

void DocumentController::onDiskFileChanged(const QString &path)
{
    const DocumentId id = findByCanonicalPath(path);
    DocumentRecord *r = record(id);
    if (!r || !r->editor || r->loadState != LoadState::Ready)
        return;
    if (!QFileInfo::exists(path))
        return;
    watchFile(path);

    DiskVersion disk;
    if (!DiskVersion::readFromFile(path, disk))
        return;
    if (r->diskVersion.valid() && disk.sha256 == r->diskVersion.sha256)
        return;

    if (!r->editor->isModified() && !r->hasRecoveredDraft) {
        int line = 0, col = 0;
        r->editor->getCursorPosition(&line, &col);
        const DecodedText dec = decodeBytes(disk.rawBytes);
        r->diskVersion = disk;
        r->encoding = dec.encoding;
        r->hasBom = dec.hasBom;
        r->eol = dec.eol;
        r->decodeLossy = dec.lossy;
        const QString display = (dec.eol == EolStyle::Mixed) ? dec.text : normalizeEolToLf(dec.text);
        r->editor->setReadOnly(dec.lossy);
        r->editor->setText(display);
        r->editor->setModified(false);
        r->editor->setCursorPosition(qMin(line, qMax(0, r->editor->lines() - 1)), col);
        return;
    }

    r->externalConflict = true;
    emit documentConflict(id, disk);
}
