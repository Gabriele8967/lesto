#include "DocumentController.h"

#include "ImageDocumentTab.h"
#include "LanguageProfile.h"
#include "LatexEditor.h"
#include "PdfDocumentTab.h"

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

QString toDisplayText(const DecodedText &dec)
{
    return (dec.eol == EolStyle::Mixed) ? dec.text : normalizeEolToLf(dec.text);
}

// Percorso veloce a zero copie UTF-16 per file UTF-8 validi senza NUL:
// valida RFC-3629 e rileva EOL in una singola scansione sui byte grezzi.
bool tryFastUtf8Decode(const QByteArray &raw,
                       std::optional<TextEncoding> forcedEncoding,
                       DecodedText &metaOut,
                       QByteArray &utf8DisplayOut)
{
    if (forcedEncoding.has_value() && *forcedEncoding != TextEncoding::Utf8)
        return false;

    const int total = raw.size();
    const auto *p = reinterpret_cast<const unsigned char *>(raw.constData());
    int start = 0;
    bool hasBom = false;

    if (total >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) {
        hasBom = true;
        start = 3;
    } else if (!forcedEncoding.has_value() && total >= 2 &&
               ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) {
        return false; // UTF-16 BOM
    }

    int crlf = 0, lf = 0, cr = 0;
    int i = start;
    while (i < total) {
        const unsigned char b = p[i];
        if (b < 0x80) {
            if (b == 0)
                return false; // NUL: usa percorso decodeBytes per sostituzione sicura
            if (b == '\r') {
                if (i + 1 < total && p[i + 1] == '\n') {
                    ++crlf;
                    i += 2;
                    continue;
                }
                ++cr;
            } else if (b == '\n') {
                ++lf;
            }
            ++i;
            continue;
        }
        if (b >= 0xC2 && b <= 0xDF) {
            if (i + 1 >= total || (p[i + 1] & 0xC0) != 0x80)
                return false;
            i += 2;
        } else if (b == 0xE0) {
            if (i + 2 >= total || p[i + 1] < 0xA0 || p[i + 1] > 0xBF || (p[i + 2] & 0xC0) != 0x80)
                return false;
            i += 3;
        } else if ((b >= 0xE1 && b <= 0xEC) || (b >= 0xEE && b <= 0xEF)) {
            if (i + 2 >= total || (p[i + 1] & 0xC0) != 0x80 || (p[i + 2] & 0xC0) != 0x80)
                return false;
            i += 3;
        } else if (b == 0xED) {
            if (i + 2 >= total || p[i + 1] < 0x80 || p[i + 1] > 0x9F || (p[i + 2] & 0xC0) != 0x80)
                return false;
            i += 3;
        } else if (b == 0xF0) {
            if (i + 3 >= total || p[i + 1] < 0x90 || p[i + 1] > 0xBF ||
                (p[i + 2] & 0xC0) != 0x80 || (p[i + 3] & 0xC0) != 0x80)
                return false;
            i += 4;
        } else if (b >= 0xF1 && b <= 0xF3) {
            if (i + 3 >= total || (p[i + 1] & 0xC0) != 0x80 ||
                (p[i + 2] & 0xC0) != 0x80 || (p[i + 3] & 0xC0) != 0x80)
                return false;
            i += 4;
        } else if (b == 0xF4) {
            if (i + 3 >= total || p[i + 1] < 0x80 || p[i + 1] > 0x8F ||
                (p[i + 2] & 0xC0) != 0x80 || (p[i + 3] & 0xC0) != 0x80)
                return false;
            i += 4;
        } else {
            return false;
        }
    }

    const int kinds = (crlf > 0 ? 1 : 0) + (lf > 0 ? 1 : 0) + (cr > 0 ? 1 : 0);
    EolStyle eol = EolStyle::LF;
    if (kinds > 1)
        eol = EolStyle::Mixed;
    else if (crlf > 0)
        eol = EolStyle::CRLF;
    else if (cr > 0)
        eol = EolStyle::CR;

    metaOut = DecodedText{};
    metaOut.encoding = TextEncoding::Utf8;
    metaOut.hasBom = hasBom;
    metaOut.eol = eol;
    metaOut.lossy = false;

    if (eol == EolStyle::LF || eol == EolStyle::Mixed) {
        utf8DisplayOut = hasBom ? raw.mid(3) : raw;
    } else {
        utf8DisplayOut.clear();
        utf8DisplayOut.reserve(total - start);
        for (int k = start; k < total; ++k) {
            if (p[k] == '\r') {
                if (k + 1 < total && p[k + 1] == '\n')
                    ++k;
                utf8DisplayOut.append('\n');
            } else {
                utf8DisplayOut.append(char(p[k]));
            }
        }
    }
    return true;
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
#ifdef __APPLE__
    out.mtimeNs = qint64(st.st_mtimespec.tv_sec) * 1000000000LL + qint64(st.st_mtimespec.tv_nsec);
#else
    out.mtimeNs = qint64(st.st_mtim.tv_sec) * 1000000000LL + qint64(st.st_mtim.tv_nsec);
#endif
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

QString DocumentController::encodingToName(TextEncoding enc)
{
    switch (enc) {
    case TextEncoding::Utf8: return QStringLiteral("utf8");
    case TextEncoding::Utf16LE: return QStringLiteral("utf16le");
    case TextEncoding::Utf16BE: return QStringLiteral("utf16be");
    case TextEncoding::Windows1252: return QStringLiteral("windows-1252");
    case TextEncoding::Latin1: return QStringLiteral("latin1");
    }
    return QStringLiteral("utf8");
}

std::optional<TextEncoding> DocumentController::encodingFromName(const QString &name)
{
    const QString n = name.trimmed().toLower();
    if (n == QLatin1String("utf8") || n == QLatin1String("utf-8"))
        return TextEncoding::Utf8;
    if (n == QLatin1String("utf16le") || n == QLatin1String("utf-16le"))
        return TextEncoding::Utf16LE;
    if (n == QLatin1String("utf16be") || n == QLatin1String("utf-16be"))
        return TextEncoding::Utf16BE;
    if (n == QLatin1String("windows-1252") || n == QLatin1String("win1252") || n == QLatin1String("cp1252"))
        return TextEncoding::Windows1252;
    if (n == QLatin1String("latin1") || n == QLatin1String("iso-8859-1"))
        return TextEncoding::Latin1;
    return std::nullopt;
}

QString DocumentController::eolToName(EolStyle eol)
{
    switch (eol) {
    case EolStyle::LF: return QStringLiteral("lf");
    case EolStyle::CRLF: return QStringLiteral("crlf");
    case EolStyle::CR: return QStringLiteral("cr");
    case EolStyle::Mixed: return QStringLiteral("mixed");
    }
    return QStringLiteral("lf");
}

std::optional<EolStyle> DocumentController::eolFromName(const QString &name)
{
    const QString n = name.trimmed().toLower();
    if (n == QLatin1String("lf"))
        return EolStyle::LF;
    if (n == QLatin1String("crlf"))
        return EolStyle::CRLF;
    if (n == QLatin1String("cr"))
        return EolStyle::CR;
    if (n == QLatin1String("mixed"))
        return EolStyle::Mixed;
    return std::nullopt;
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
    m_draftPool.setMaxThreadCount(1);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &DocumentController::onDiskFileChanged);

    m_draftCancelState = std::make_shared<DraftCancelState>();

    m_draftTimer.setSingleShot(true);
    m_draftTimer.setInterval(800);
    connect(&m_draftTimer, &QTimer::timeout, this, &DocumentController::flushDraftsAsync);

    // #12: max-wait 5 s mai azzerato durante digitazione continua
    m_draftMaxWaitTimer.setSingleShot(true);
    m_draftMaxWaitTimer.setInterval(5000);
    connect(&m_draftMaxWaitTimer, &QTimer::timeout, this, &DocumentController::flushDraftsAsync);

    // N7: ritenta automaticamente il salvataggio delle bozze fallite ogni 5 s anche senza nuove battute
    m_draftRetryTimer.setSingleShot(false);
    m_draftRetryTimer.setInterval(5000);
    connect(&m_draftRetryTimer, &QTimer::timeout, this, &DocumentController::flushDraftsAsync);
}

DocumentController::~DocumentController()
{
    m_draftTimer.stop();
    m_draftMaxWaitTimer.stop();
    m_draftRetryTimer.stop();
    if (m_draftCancelState) {
        QMutexLocker lk(&m_draftCancelState->mu);
        m_draftCancelState->abortAll = true;
    }
    m_draftPool.waitForDone();
    m_draftJobActive = false;
    m_inFlightDraftIds.clear();
    for (const QString &draftId : std::as_const(m_deferredDraftRemovals))
        SessionManager::removeDraft(m_instanceId, draftId);
    m_deferredDraftRemovals.clear();
    m_ioPool.waitForDone();
    qDeleteAll(m_records);
    m_records.clear();
    m_widgetToId.clear();
    m_order.clear();
}

void DocumentController::setDraftAutosaveIntervalsForTest(int debounceMs, int maxWaitMs, int retryMs)
{
    if (debounceMs > 0)
        m_draftTimer.setInterval(debounceMs);
    if (maxWaitMs > 0)
        m_draftMaxWaitTimer.setInterval(maxWaitMs);
    if (retryMs > 0)
        m_draftRetryTimer.setInterval(retryMs);
}

QString DocumentController::canonicalizePath(const QString &path) const
{
    if (path.isEmpty())
        return {};
    const QFileInfo fi(path);
    const QString canon = fi.canonicalFilePath();
    if (!canon.isEmpty())
        return canon;
    // Se il percorso non esiste più o non ancora (es. vecchio percorso dopo rinomina),
    // risolve il più vicino antenato esistente così i symlink (es. /var -> /private/var su macOS) combaciano.
    QString cur = QDir::cleanPath(fi.absoluteFilePath());
    QStringList tail;
    while (!cur.isEmpty()) {
        const QFileInfo cfi(cur);
        const QString c = cfi.canonicalFilePath();
        if (!c.isEmpty()) {
            QString res = c;
            for (int i = tail.size() - 1; i >= 0; --i)
                res = QDir(res).filePath(tail.at(i));
            return QDir::cleanPath(res);
        }
        const QString parent = QDir::cleanPath(cfi.path());
        if (parent == cur)
            break;
        tail.push_back(cfi.fileName());
        cur = parent;
    }
    return fi.absoluteFilePath();
}

void DocumentController::wireEditor(DocumentRecord *rec)
{
    if (!rec || !rec->editor)
        return;
    const DocumentId id = rec->id;
    connect(rec->editor, &LatexEditor::revisionChanged, this, [this, id](quint64 rev) {
        if (m_suppressEditSignals)
            return;
        DocumentRecord *r = record(id);
        if (!r || r->loadState != LoadState::Ready)
            return;
        if (r->isPreview)
            r->isPreview = false;
        if (r->filePath.isEmpty() && r->languageId == QLatin1String("text") && !r->userChoseLanguage &&
            !r->proposalDismissed && r->editor) {
            const QString prop = LanguageDetector::proposeFromContent(r->editor->utf8Text()).languageId;
            if (prop != r->proposedLanguageId)
                r->proposedLanguageId = prop;
        }
        scheduleDraftAutosave();
        emit documentTitleChanged(id);
        emit documentEdited(id, rev);
    });
}

DocumentId DocumentController::newUntitled(ProjectId ownerProjectId,
                                           const QString &ownerProjectDir,
                                           const QString &langId,
                                           bool insertTemplate)
{
    auto *rec = new DocumentRecord;
    rec->id = m_nextId++;
    rec->ownerProjectId = ownerProjectId;
    rec->ownerProjectDir = ownerProjectDir;
    rec->draftId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    rec->languageId = langId.isEmpty() ? QStringLiteral("text") : langId;
    rec->userChoseLanguage = (!langId.isEmpty() && langId != QLatin1String("text"));
    rec->loadState = LoadState::Ready;
    rec->hasFormatMeta = true;
    rec->editor = new LatexEditor;
    rec->editor->setLanguage(rec->languageId);
    rec->editor->setReadOnly(false);
    rec->editor->setEmptyHint(
        tr("<p>Scrivi qui, oppure</p>"
           "<p><b>Ctrl+O</b>&nbsp; apri un file &nbsp;·&nbsp; <b>Ctrl+Shift+O</b>&nbsp; apri una cartella<br>"
           "<b>Ctrl+P</b>&nbsp; cerca un file &nbsp;·&nbsp; <b>Ctrl+L</b>&nbsp; scegli il linguaggio</p>"));

    if (insertTemplate) {
        if (const LanguageProfile *p = LanguageRegistry::instance().findById(rec->languageId)) {
            if (!p->templateCode.isEmpty()) {
                rec->editor->setText(p->templateCode);
                rec->editor->setModified(true);
            }
        }
    }

    wireEditor(rec);

    m_records.insert(rec->id, rec);
    m_widgetToId.insert(rec->editor, rec->id);
    m_order.push_back(rec->id);
    emit documentCreated(rec->id, rec->editor);
    return rec->id;
}

QWidget *DocumentRecord::tabWidget() const
{
    return editor ? static_cast<QWidget *>(editor.data()) : customWidget.data();
}

bool DocumentController::isKnownTextFileName(const QString &absPath)
{
    const QFileInfo fi(absPath);
    const QString ext = fi.suffix().toLower();
    if (!ext.isEmpty()) {
        static const QSet<QString> plainTextExts{
            QStringLiteral("txt"),  QStringLiteral("text"), QStringLiteral("log"),   QStringLiteral("csv"),
            QStringLiteral("tsv"),  QStringLiteral("nfo"),  QStringLiteral("cfg"),   QStringLiteral("conf"),
            QStringLiteral("diff"), QStringLiteral("patch"),QStringLiteral("env"),   QStringLiteral("rst"),
            QStringLiteral("adoc"), QStringLiteral("org"),  QStringLiteral("tex"),   QStringLiteral("bib"),
            QStringLiteral("sty"),  QStringLiteral("cls"),  QStringLiteral("dtx"),   QStringLiteral("ins"),
            QStringLiteral("md"),   QStringLiteral("markdown"), QStringLiteral("mdx"),
        };
        if (plainTextExts.contains(ext))
            return true;
    }
    const QString nameLower = fi.fileName().toLower();
    static const QSet<QString> plainTextNames{
        QStringLiteral(".gitignore"),     QStringLiteral(".gitattributes"), QStringLiteral(".editorconfig"),
        QStringLiteral(".env"),           QStringLiteral("readme"),         QStringLiteral("license"),
        QStringLiteral("copying"),        QStringLiteral("changelog"),      QStringLiteral("authors"),
    };
    if (plainTextNames.contains(nameLower))
        return true;

    const LanguageProfile *prof = LanguageRegistry::instance().detectForFile(absPath);
    return prof && prof->id != QLatin1String("text");
}

bool DocumentController::hasBinaryContent(const QByteArray &rawBytes)
{
    if (rawBytes.isEmpty())
        return false;
    // UTF-16 con BOM valido è testo, NON binario (contiene byte 0x00 per i caratteri ASCII).
    if (rawBytes.size() >= 2) {
        const unsigned char b0 = static_cast<unsigned char>(rawBytes[0]);
        const unsigned char b1 = static_cast<unsigned char>(rawBytes[1]);
        if ((b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF))
            return false;
    }
    // Scansione SIMD (memchr) su TUTTI i byte del buffer: anche un NUL oltre gli 8 KB è binario!
    if (rawBytes.indexOf('\0') >= 0)
        return true;

    // Rapporto elevato di byte di controllo non stampabili nei primi 8 KB
    const int sampleLen = qMin(rawBytes.size(), 8192);
    int ctrlCount = 0;
    for (int i = 0; i < sampleLen; ++i) {
        const unsigned char c = static_cast<unsigned char>(rawBytes[i]);
        if (c < 0x09 || (c >= 0x0E && c <= 0x1F) || c == 0x7F)
            ++ctrlCount;
    }
    return sampleLen >= 32 && ctrlCount * 10 > sampleLen * 3;
}

DocumentKind DocumentController::detectFileKind(const QString &absPath,
                                                qint64 *sizeOut,
                                                bool *detectedPdfByContentOut)
{
    if (detectedPdfByContentOut)
        *detectedPdfByContentOut = false;
    const QFileInfo fi(absPath);
    if (sizeOut)
        *sizeOut = fi.exists() ? fi.size() : -1;

    const bool hasPdfExt = fi.suffix().compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0;
    QFile f(absPath);
    if (!f.open(QIODevice::ReadOnly)) {
        // File illeggibile (permessi negati): lascialo gestire dal percorso Text -> LoadFailed (#3)
        return DocumentKind::Text;
    }
    const QByteArray head = f.read(8192);
    f.close();

    // 1) Estensione .pdf -> sempre visualizzatore PDF (mostra errore chiaro anche per PDF corrotti).
    if (hasPdfExt)
        return DocumentKind::Pdf;

    // 2) Firma "%PDF-" valida SOLO a offset 0 e SOLO se il file NON ha un'estensione testuale nota (x3.sh).
    if (!isKnownTextFileName(absPath) && head.startsWith("%PDF-")) {
        if (detectedPdfByContentOut)
            *detectedPdfByContentOut = true;
        return DocumentKind::Pdf;
    }

    // 3) Immagini (PNG, JPG, WebP, GIF, BMP, ICO, TIFF, SVG, ecc.) -> scheda visualizzatore immagine.
    static const QSet<QString> imageExts{
        QStringLiteral("png"),  QStringLiteral("jpg"),  QStringLiteral("jpeg"), QStringLiteral("webp"),
        QStringLiteral("gif"),  QStringLiteral("bmp"),  QStringLiteral("ico"),  QStringLiteral("tif"),
        QStringLiteral("tiff"), QStringLiteral("svg"),  QStringLiteral("ppm"),  QStringLiteral("pgm"),
        QStringLiteral("pbm"),  QStringLiteral("xbm"),  QStringLiteral("xpm"),  QStringLiteral("avif"),
        QStringLiteral("heic"),
    };
    if (imageExts.contains(fi.suffix().toLower()))
        return DocumentKind::Image;

    if (hasBinaryContent(head))
        return DocumentKind::Binary;

    return DocumentKind::Text;
}

DocumentId DocumentController::openFile(ProjectId ownerProjectId,
                                        const QString &ownerProjectDir,
                                        const QString &path,
                                        const QString &projectDirForDetect,
                                        bool preview,
                                        int targetLine,
                                        int targetCol,
                                        DocumentId reuseDocId)
{
    const QString canon = canonicalizePath(path);
    if (canon.isEmpty())
        return 0;

    if (const DocumentId existing = findByCanonicalPath(canon); existing != 0) {
        if (DocumentRecord *rec = record(existing)) {
            if (!preview && rec->isPreview) {
                rec->isPreview = false;
                emit documentTitleChanged(existing);
            }
            if (rec->editor && rec->loadState == LoadState::Ready) {
                if (targetLine > 0)
                    rec->editor->goToLine(targetLine, targetCol);
                else
                    rec->editor->setFocus();
            } else if (rec->customWidget) {
                rec->customWidget->setFocus();
            }
        }
        return existing;
    }

    qint64 detectedSize = -1;
    bool detectedPdfByContent = false;
    const DocumentKind kind = detectFileKind(canon, &detectedSize, &detectedPdfByContent);

    // File PDF, immagini o binari: scheda dedicata (mai caricati come testo modificabile, nessuna bozza!)
    if (kind == DocumentKind::Pdf || kind == DocumentKind::Image || kind == DocumentKind::Binary) {
        if (reuseDocId != 0) {
            if (DocumentRecord *cand = record(reuseDocId);
                cand &&
                (cand->kind != DocumentKind::Text ||
                 (cand->editor && !cand->editor->isModified() && !cand->hasRecoveredDraft &&
                  cand->loadState != LoadState::Loading))) {
                closeDocument(reuseDocId, true);
            }
        }
        auto *rec = new DocumentRecord;
        rec->id = m_nextId++;
        rec->ownerProjectId = ownerProjectId;
        rec->ownerProjectDir = ownerProjectDir;
        rec->kind = kind;
        rec->forceReadOnly = true;
        rec->filePath = canon;
        rec->isPreview = preview;
        rec->loadState = LoadState::Ready;
        rec->languageId = (kind == DocumentKind::Pdf)     ? QStringLiteral("pdf")
                          : (kind == DocumentKind::Image) ? QStringLiteral("image")
                                                          : QStringLiteral("binary");

        const DocumentId docId = rec->id;
        if (kind == DocumentKind::Pdf) {
            auto *pdfTab = new PdfDocumentTab(canon, detectedPdfByContent);
            connect(pdfTab, &PdfDocumentTab::openAsReadOnlyTextRequested, this,
                    [this, docId] { openBinaryAsReadOnlyText(docId); });
            rec->customWidget = pdfTab;
        } else if (kind == DocumentKind::Image) {
            auto *imgTab = new ImageDocumentTab(canon);
            connect(imgTab, &ImageDocumentTab::openAsReadOnlyTextRequested, this,
                    [this, docId] { openBinaryAsReadOnlyText(docId); });
            rec->customWidget = imgTab;
        } else {
            auto *binW = new BinaryFilePlaceholder(canon, detectedSize);
            connect(binW, &BinaryFilePlaceholder::openAsReadOnlyTextRequested, this,
                    [this, docId] { openBinaryAsReadOnlyText(docId); });
            rec->customWidget = binW;
        }

        m_records.insert(rec->id, rec);
        m_widgetToId.insert(rec->customWidget, rec->id);
        m_order.push_back(rec->id);
        emit documentCreated(rec->id, nullptr);
        emit documentTitleChanged(rec->id);
        emit documentReady(rec->id, 0, 0);
        return rec->id;
    }

    DocumentRecord *rec = nullptr;
    bool reused = false;
    if (reuseDocId != 0) {
        rec = record(reuseDocId);
        if (rec && rec->kind == DocumentKind::Text && rec->editor) {
            reused = true;
            if (!rec->filePath.isEmpty())
                unwatchFile(rec->filePath);
        } else {
            // Riuso di una scheda preview PDF/binaria pulita: chiude il vecchio widget/thread prima di aprire il testo!
            if (rec && rec->isPreview && rec->kind != DocumentKind::Text)
                closeDocument(reuseDocId, true);
            rec = nullptr;
        }
    }

    if (!rec) {
        rec = new DocumentRecord;
        rec->id = m_nextId++;
        rec->draftId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        rec->editor = new LatexEditor;
        wireEditor(rec);
        m_records.insert(rec->id, rec);
        m_widgetToId.insert(rec->editor, rec->id);
        m_order.push_back(rec->id);
    }

    rec->ownerProjectId = ownerProjectId;
    rec->ownerProjectDir = ownerProjectDir;
    rec->kind = DocumentKind::Text;
    rec->forceReadOnly = false;
    rec->isBuiltinSample = false;
    rec->filePath = canon;
    rec->conflictRecoveryTitle.clear();
    rec->isPreview = preview;
    rec->loadState = LoadState::Loading;
    ++rec->loadGen;
    rec->loadError.clear();
    rec->decodeLossy = false;
    rec->hasFormatMeta = true;
    rec->diskVersion = DiskVersion{};
    rec->baseDiskVersion = DiskVersion{};
    rec->hasBaseDiskVersion = false;
    rec->needsBaseVerification = false;
    rec->externalConflict = false;
    rec->hasRecoveredDraft = false;
    rec->draftPersistFailed = false;
    rec->lastDraftError.clear();
    rec->userChoseLanguage = false;
    rec->proposalDismissed = false;
    rec->proposedLanguageId.clear();
    // I2 (#3): sola lettura finché il caricamento asincrono non riesce!
    rec->editor->setReadOnly(true);

    const LanguageProfile *initialProf = LanguageRegistry::instance().detectForFile(canon);
    rec->languageId = initialProf ? initialProf->id : QStringLiteral("text");
    rec->editor->setLanguage(rec->languageId);
    LanguageRegistry::instance().recordUsed(rec->languageId);

    if (reused)
        emit documentReused(rec->id);
    else
        emit documentCreated(rec->id, rec->editor);
    emit documentTitleChanged(rec->id);

    startAsyncRead(rec->id, projectDirForDetect, targetLine, targetCol);
    return rec->id;
}

void DocumentController::startAsyncRead(DocumentId id,
                                        const QString &projectDirForDetect,
                                        int targetLine,
                                        int targetCol)
{
    DocumentRecord *rec = record(id);
    if (!rec || rec->filePath.isEmpty())
        return;

    struct AsyncReadOut {
        bool readOk = false;
        QString readError;
        bool isBinaryFull = false;
        DiskVersion disk;
        DecodedText decoded;
        bool fastUtf8 = false;
        QByteArray utf8Display;
        QString detectedLangId;
        IndentStyle indentStyle;
    };

    const QString expectedPath = rec->filePath;
    const quint64 gen = rec->loadGen;
    const std::optional<TextEncoding> hintEnc =
        (rec->hasRecoveredDraft && rec->hasFormatMeta) ? std::optional<TextEncoding>(rec->encoding) : std::nullopt;

    auto *watcher = new QFutureWatcher<AsyncReadOut>(this);
    connect(watcher, &QFutureWatcher<AsyncReadOut>::finished, this,
            [this, watcher, id, gen, expectedPath, targetLine, targetCol] {
        watcher->deleteLater();
        DocumentRecord *r = record(id);
        if (!r || !r->editor || r->loadGen != gen || r->filePath != expectedPath)
            return;

        const AsyncReadOut out = watcher->result();

        if (!out.readOk) {
            if (!r->hasRecoveredDraft) {
                // I2 (#3): lettura fallita -> LoadFailed + readOnly, MAI documento vuoto salvabile!
                r->loadState = LoadState::LoadFailed;
                r->loadError = out.readError;
                r->editor->setReadOnly(true);
                emit documentLoadFailed(id, out.readError);
            } else {
                // Bozza recuperata ma il file sul disco non è più leggibile -> richiedi verifica prima di salvare
                r->needsBaseVerification = true;
            }
            emit documentLoadCompleted(id);
            return;
        }

        // Registra sempre i metadati della versione attuale sul disco (senza trattenere rawBytes in RAM)
        r->diskVersion = out.disk.metadataOnly();

        // Conferma classificazione binaria sui byte COMPLETI (anche NUL dopo 8 KB):
        // un binario non deve mai diventare testo modificabile/salvabile!
        if (out.isBinaryFull && !r->forceReadOnly && !r->hasRecoveredDraft) {
            convertTextTabToBinary(id, out.disk.size);
            emit documentLoadCompleted(id);
            return;
        }

        if (!out.detectedLangId.isEmpty() && out.detectedLangId != r->languageId && !r->userChoseLanguage) {
            r->languageId = out.detectedLangId;
            r->editor->setLanguage(r->languageId);
            LanguageRegistry::instance().recordUsed(r->languageId);
        }
        r->editor->setIndentStyle(out.indentStyle);

        // I3 (#1), N1 (c1.sh), N2 (c2.sh): se una bozza è già stata recuperata per questo documento,
        // NON sovrascrivere MAI il buffer recuperato né l'encoding valida della bozza!
        if (r->hasRecoveredDraft) {
            if (!r->hasFormatMeta) {
                // Bozza legacy senza metadati di formato (#8): adotta formato disco SOLO se valido!
                // Se il disco non è UTF-8 (es. Windows-1252), conserva "codifica sconosciuta" (hasFormatMeta=false)
                // fino a scelta esplicita, preservando il testo recuperato!
                r->eol = out.decoded.eol;
                if (!out.decoded.lossy) {
                    r->encoding = out.decoded.encoding;
                    r->hasBom = out.decoded.hasBom;
                    r->hasFormatMeta = true;
                } else {
                    emit documentDecodeIssue(
                        id, tr("Codifica originale di «%1» non UTF-8: scegli la codifica prima di salvare la bozza recuperata.")
                                .arg(QFileInfo(expectedPath).fileName()));
                }
            }
            // NON impostare MAI decodeLossy=true su una bozza già recuperata (N2 / c2.sh)!
            r->decodeLossy = false;
            watchFile(expectedPath);
            checkDraftDiskConflict(r);
            emit documentFormatChanged(id);
            emit documentTitleChanged(id);
            emit documentLoadCompleted(id);
            emit documentReady(id, targetLine, targetCol);
            return;
        }

        // Lettura ordinaria dal disco: questa è la versione di base pulita del documento
        r->baseDiskVersion = out.disk.metadataOnly();
        r->hasBaseDiskVersion = true;
        r->needsBaseVerification = false;
        r->externalConflict = false;
        r->encoding = out.decoded.encoding;
        r->hasBom = out.decoded.hasBom;
        r->eol = out.decoded.eol;
        r->hasFormatMeta = true;
        r->decodeLossy = out.decoded.lossy;

        if (out.decoded.lossy && !r->forceReadOnly) {
            // I4 (#8): byte non UTF-8 validi -> sola lettura + banner scelta codifica!
            r->loadState = LoadState::Ready;
            r->editor->setUtf8Text(toDisplayText(out.decoded).toUtf8());
            r->editor->setModified(false);
            r->editor->setReadOnly(true);
            watchFile(expectedPath);
            emit documentDecodeIssue(
                id, tr("«%1» contiene byte non UTF-8: aperto in sola lettura per evitare corruzione.")
                        .arg(QFileInfo(expectedPath).fileName()));
            emit documentTitleChanged(id);
            emit documentLoadCompleted(id);
            emit documentReady(id, targetLine, targetCol);
            return;
        }

        if (r->forceReadOnly) {
            // File binario aperto esplicitamente come testo in sola lettura (mai modificabile né salvabile):
            // sostituisce eventuali byte NUL (che troncherebbero SCI_SETTEXT) con il simbolo visibile ␀.
            r->decodeLossy = false;
            r->editor->setReadOnly(true);
            if (out.fastUtf8) {
                r->editor->setUtf8Text(out.utf8Display);
            } else {
                QString safeText = toDisplayText(out.decoded);
                safeText.replace(QChar(0), QChar(0x2400));
                r->editor->setUtf8Text(safeText.toUtf8());
            }
            r->editor->setModified(false);
            r->editor->setCursorPosition(0, 0);
            r->loadState = LoadState::Ready;
            emit documentTitleChanged(id);
            emit documentLoadCompleted(id);
            emit documentReady(id, targetLine, targetCol);
            return;
        }

        r->editor->setReadOnly(false);
        if (out.fastUtf8)
            r->editor->setUtf8Text(out.utf8Display);
        else
            r->editor->setUtf8Text(toDisplayText(out.decoded).toUtf8());
        r->editor->setModified(false);
        if (targetLine > 0)
            r->editor->goToLine(targetLine, targetCol, /*takeFocus=*/false); // la lettura è asincrona: non rubare il fuoco
        else
            r->editor->setCursorPosition(0, 0);
        r->loadState = LoadState::Ready;
        watchFile(expectedPath);
        emit documentTitleChanged(id);
        emit documentLoadCompleted(id);
        emit documentReady(id, targetLine, targetCol);
    });

    // N6: cattura un'istantanea immutabile O(1) dei profili nel thread grafico prima di lanciare il worker!
    const auto profilesSnapshot = LanguageRegistry::instance().snapshotProfiles();

    watcher->setFuture(QtConcurrent::run(&m_ioPool, [expectedPath, projectDirForDetect, hintEnc, profilesSnapshot]() -> AsyncReadOut {
        AsyncReadOut out;
        out.readOk = DiskVersion::readFromFile(expectedPath, out.disk, &out.readError);
        if (!out.readOk)
            return out;
        out.isBinaryFull = hasBinaryContent(out.disk.rawBytes);
        out.fastUtf8 = tryFastUtf8Decode(out.disk.rawBytes, hintEnc, out.decoded, out.utf8Display);
        if (!out.fastUtf8)
            out.decoded = decodeBytes(out.disk.rawBytes, hintEnc);
        if (profilesSnapshot) {
            out.detectedLangId = LanguageDetector::detectForFile(expectedPath, out.disk.rawBytes, projectDirForDetect, *profilesSnapshot);
            const LanguageProfile *p = LanguageRegistry::findInSnapshot(*profilesSnapshot, out.detectedLangId);
            out.indentStyle = LanguageDetector::detectIndentStyle(expectedPath, out.disk.rawBytes, p);
        } else {
            out.detectedLangId = QStringLiteral("text");
        }
        // Rilascia subito i byte grezzi dal DiskVersion: i metadati (stat + SHA-256) bastano per i controlli futuri.
        out.disk.rawBytes.clear();
        return out;
    }));
}

void DocumentController::checkDraftDiskConflict(DocumentRecord *r)
{
    if (!r || !r->hasRecoveredDraft || r->filePath.isEmpty() || !r->diskVersion.valid())
        return;
    // N1 (c1.sh): confronta la versione di base della bozza con la versione attuale sul disco!
    // Se manca la base (bozza legacy) oppure lo SHA-256 differisce, segnala conflitto esterno!
    const bool mismatch =
        !r->hasBaseDiskVersion || !r->baseDiskVersion.valid() || (r->baseDiskVersion.sha256 != r->diskVersion.sha256);
    if (mismatch) {
        r->externalConflict = true;
        r->needsBaseVerification = true;
        emit documentConflict(r->id, r->diskVersion);
    } else {
        // Disco identico alla base: allinea stat e azzera flag di conflitto
        r->baseDiskVersion = r->diskVersion;
        r->externalConflict = false;
        r->needsBaseVerification = false;
    }
}

int DocumentController::recoverDrafts(const QString &projectFilter,
                                      const QString &fileFilter,
                                      ProjectId currentProjectId,
                                      const QString &currentProjectDir,
                                      DocumentId reusableEmptyDocId)
{
    const QVector<RecoveredDraft> drafts =
        SessionManager::loadRecoverableDrafts(m_instanceId, projectFilter, fileFilter);
    if (drafts.isEmpty())
        return 0;

    int recoveredCount = 0;
    bool usedReusable = false;

    for (const RecoveredDraft &d : drafts) {
        // #10: deduplica PRIMA dell'adozione e SOLO sulla coppia direttamente letta (d.instanceId, d.draftId),
        // MAI su (originInstanceId, originDraftId): due istanze che hanno modificato diversamente la stessa
        // bozza orfana devono produrre ENTRAMBE le versioni visibili!
        DocumentId dupId = 0;
        for (DocumentId id : m_order) {
            const DocumentRecord *cand = m_records.value(id);
            if (!cand)
                continue;
            if (cand->draftId == d.draftId ||
                (!d.instanceId.isEmpty() && !d.draftId.isEmpty() &&
                 cand->sourceInstanceId == d.instanceId && cand->sourceDraftId == d.draftId)) {
                dupId = id;
                break;
            }
        }
        if (dupId != 0)
            continue;

        // #9, #10: adotta atomicamente assegnando un NUOVO draftId locale (origin preservato come provenienza!)
        QString newLocalId;
        const bool adopted = SessionManager::adoptDraft(d, m_instanceId, &newLocalId);
        const QString effDraftId = adopted ? newLocalId : d.draftId;
        const QString origInst = d.originInstanceId.isEmpty() ? d.instanceId : d.originInstanceId;
        const QString origDraft = d.originDraftId.isEmpty() ? d.draftId : d.originDraftId;

        if (adopted)
            SessionManager::retireRenameFallback(d.instanceId, d.draftId, d.generation);

        DocumentRecord *rec = nullptr;
        bool isConflictCopy = false;
        bool needDiskProbe = false;
        const QString canonDraftFile = d.filePath.isEmpty() ? QString() : canonicalizePath(d.filePath);

        if (!canonDraftFile.isEmpty()) {
            const DocumentId existingId = findByCanonicalPath(canonDraftFile);
            if (existingId != 0) {
                DocumentRecord *existing = record(existingId);
                // Bozza di un SVG riaperto come immagine: torna al sorgente, così la bozza resta legata al file.
                if (existing && existing->kind == DocumentKind::Image && isKnownTextFileName(canonDraftFile))
                    openBinaryAsReadOnlyText(existingId);
                // CRITICO: riutilizza la scheda esistente SOLO se è pulita o ancora in caricamento!
                // Se ha già modifiche non salvate o una bozza recuperata, apri una copia di recupero distinta
                // così non si perdono MAI modifiche già presenti nell'editor!
                const bool existingCleanOrLoading =
                    existing && existing->kind == DocumentKind::Text && !existing->hasRecoveredDraft &&
                    (existing->loadState == LoadState::Loading ||
                     (existing->editor && !existing->editor->isModified()));
                if (existingCleanOrLoading)
                    rec = existing;
                else
                    isConflictCopy = true;
            }
        }

        if (!rec) {
            if (!isConflictCopy && !usedReusable && reusableEmptyDocId != 0) {
                DocumentRecord *cand = record(reusableEmptyDocId);
                if (cand && cand->filePath.isEmpty() && cand->editor && cand->editor->length() == 0 &&
                    !cand->hasRecoveredDraft) {
                    rec = cand;
                    usedReusable = true;
                }
            }
            if (!rec) {
                const ProjectId ownerId =
                    (!d.projectDir.isEmpty() && QDir(d.projectDir).absolutePath() == QDir(currentProjectDir).absolutePath())
                        ? currentProjectId
                        : (d.projectDir.isEmpty() ? currentProjectId : 0);
                const QString ownerDir = d.projectDir.isEmpty() ? currentProjectDir : d.projectDir;
                const DocumentId nid = newUntitled(ownerId, ownerDir, d.languageId, false);
                rec = record(nid);
            }
            if (!isConflictCopy && !canonDraftFile.isEmpty())
                needDiskProbe = true;
        }

        if (!rec || !rec->editor)
            continue;

        // I3 (#1): marca hasRecoveredDraft PRIMA di setText così nessun caricamento asincrono dal disco
        // può sovrascrivere la bozza!
        rec->draftId = effDraftId;
        rec->sourceInstanceId = d.instanceId;
        rec->sourceDraftId = d.draftId;
        rec->originInstanceId = origInst;
        rec->originDraftId = origDraft;
        rec->filePath = isConflictCopy ? QString() : canonDraftFile;
        rec->conflictRecoveryTitle =
            isConflictCopy ? tr("%1 (recupero)").arg(QFileInfo(canonDraftFile).fileName()) : QString();
        if (!d.projectDir.isEmpty())
            rec->ownerProjectDir = d.projectDir;
        rec->languageId = d.languageId.isEmpty() ? QStringLiteral("text") : d.languageId;
        rec->hasRecoveredDraft = true;
        rec->loadState = LoadState::Ready;
        rec->decodeLossy = false;
        rec->loadError.clear();

        // #8, N2: ripristina codifica, BOM ed EOL persistiti con la bozza!
        if (d.hasFormatMeta) {
            if (auto enc = encodingFromName(d.encodingName))
                rec->encoding = *enc;
            rec->hasBom = d.hasBom;
            if (auto eol = eolFromName(d.eolName))
                rec->eol = *eol;
            rec->hasFormatMeta = true;
        } else {
            rec->hasFormatMeta = false;
        }

        // N1 (c1.sh): ripristina la versione di base su disco da cui è partita la bozza!
        if (d.hasBaseDiskVersion && !d.baseDiskSha256.isEmpty()) {
            rec->hasBaseDiskVersion = true;
            rec->baseDiskVersion = DiskVersion{};
            rec->baseDiskVersion.sha256 = d.baseDiskSha256;
            rec->baseDiskVersion.size = d.baseDiskSize;
            rec->baseDiskVersion.mtimeNs = d.baseDiskMtimeNs;
            rec->needsBaseVerification = false;
        } else {
            // Bozza legacy senza versione di base: se ha un percorso su disco, richiedi verifica al primo salvataggio!
            rec->hasBaseDiskVersion = false;
            rec->baseDiskVersion = DiskVersion{};
            rec->needsBaseVerification = !rec->filePath.isEmpty();
        }

        rec->editor->setReadOnly(false);
        rec->editor->setLanguage(rec->languageId);
        {
            const bool prevSup = m_suppressEditSignals;
            m_suppressEditSignals = true;
            rec->editor->setUtf8Text(d.content, /*markModified=*/true);
            rec->editor->setModified(true);
            rec->editor->setCursorPosition(qMax(0, d.cursorLine), qMax(0, d.cursorCol));
            m_suppressEditSignals = prevSup;
        }

        if (!rec->filePath.isEmpty()) {
            watchFile(rec->filePath);
            if (rec->diskVersion.valid()) {
                // Il disco era già stato letto: controlla subito conflitto con la base (N1)!
                checkDraftDiskConflict(rec);
            } else if (needDiskProbe && QFileInfo::exists(rec->filePath)) {
                // Avvio senza argomenti o file non ancora letto: sonda disco in background per N1/#8!
                ++rec->loadGen;
                startAsyncRead(rec->id, rec->ownerProjectDir, d.cursorLine + 1, d.cursorCol);
            }
        }

        if (!adopted) {
            rec->draftPersistFailed = true;
            rec->lastDraftError = tr("Impossibile adottare la bozza nella directory di stato: originale conservato.");
            emit draftPersistenceFailed(rec->id, rec->lastDraftError);
            if (!m_draftRetryTimer.isActive())
                m_draftRetryTimer.start();
        }

        emit documentTitleChanged(rec->id);
        ++recoveredCount;
    }

    return recoveredCount;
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
    return w ? m_widgetToId.value(w, 0) : 0;
}

DocumentId DocumentController::findByCanonicalPath(const QString &path) const
{
    const QString canon = canonicalizePath(path);
    if (canon.isEmpty())
        return 0;
    for (DocumentId id : m_order) {
        const DocumentRecord *r = m_records.value(id);
        if (r && !r->filePath.isEmpty() && r->filePath == canon)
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

void DocumentController::promotePreview(DocumentId id)
{
    DocumentRecord *r = record(id);
    if (r && r->isPreview) {
        r->isPreview = false;
        emit documentTitleChanged(id);
    }
}

void DocumentController::convertTextTabToBinary(DocumentId id, qint64 fileSizeBytes)
{
    DocumentRecord *r = record(id);
    if (!r || r->kind != DocumentKind::Text)
        return;

    QWidget *oldWidget = r->editor.data();
    if (!r->filePath.isEmpty())
        unwatchFile(r->filePath);
    if (oldWidget)
        m_widgetToId.remove(oldWidget);

    auto *binW = new BinaryFilePlaceholder(r->filePath, fileSizeBytes);
    connect(binW, &BinaryFilePlaceholder::openAsReadOnlyTextRequested, this,
            [this, id] { openBinaryAsReadOnlyText(id); });

    r->editor = nullptr;
    r->customWidget = binW;
    r->kind = DocumentKind::Binary;
    r->forceReadOnly = true;
    r->languageId = QStringLiteral("binary");
    r->loadState = LoadState::Ready;
    r->decodeLossy = false;
    r->externalConflict = false;
    r->hasRecoveredDraft = false;
    ++r->loadGen;
    m_widgetToId.insert(binW, id);

    removeDraftSafe(r);
    emit documentWidgetReplaced(id, oldWidget, binW);
    if (oldWidget)
        oldWidget->deleteLater();
    emit documentTitleChanged(id);
    emit documentReady(id, 0, 0);
}

bool DocumentController::openBinaryAsReadOnlyText(DocumentId id)
{
    DocumentRecord *r = record(id);
    if (!r || r->kind == DocumentKind::Text || r->filePath.isEmpty())
        return false;

    // Un SVG è testo: il sorgente resta modificabile e salvabile. Tutto il resto è in sola lettura.
    const bool editable = r->kind == DocumentKind::Image && isKnownTextFileName(r->filePath);
    QString langId = QStringLiteral("text");
    if (editable) {
        if (const LanguageProfile *prof = LanguageRegistry::instance().detectForFile(r->filePath))
            langId = prof->id;
        if (r->draftId.isEmpty())
            r->draftId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }

    QWidget *oldWidget = r->customWidget.data();
    auto *ed = new LatexEditor;
    ed->setLanguage(langId);
    ed->setReadOnly(true); // fino al termine della lettura asincrona

    if (oldWidget)
        m_widgetToId.remove(oldWidget);
    r->customWidget = nullptr;
    r->editor = ed;
    r->kind = DocumentKind::Text;
    r->forceReadOnly = !editable;
    r->languageId = langId;
    r->loadState = LoadState::Loading;
    ++r->loadGen;
    wireEditor(r);
    m_widgetToId.insert(ed, id);

    emit documentWidgetReplaced(id, oldWidget, ed);
    if (oldWidget)
        oldWidget->deleteLater();
    emit documentTitleChanged(id);

    startAsyncRead(id, r->ownerProjectDir, 0, 0);
    return true;
}

void DocumentController::setLanguage(DocumentId id, const QString &langId, bool userChosen)
{
    DocumentRecord *r = record(id);
    if (!r || r->kind != DocumentKind::Text || !r->editor)
        return;
    r->languageId = langId.isEmpty() ? QStringLiteral("text") : langId;
    if (userChosen) {
        r->userChoseLanguage = true;
        r->proposedLanguageId.clear();
    }
    r->editor->setLanguage(r->languageId);
    LanguageRegistry::instance().recordUsed(r->languageId);
}

DocumentController::SaveResult DocumentController::save(DocumentId id,
                                                        const QString &explicitTargetPath,
                                                        std::optional<DiskVersion> confirmedDiskOverwrite,
                                                        bool allowOverwriteNewPath)
{
    SaveResult res;
    DocumentRecord *r = record(id);
    if (!r || r->kind != DocumentKind::Text || !r->editor) {
        res.error = tr("Questo tipo di documento non può essere salvato come testo.");
        return res;
    }
    if (r->forceReadOnly) {
        res.error = tr("File binario aperto in sola lettura: il salvataggio è disabilitato.");
        return res;
    }

    // I2 (#3): vieta salvataggio prima del completamento lettura o su lettura fallita
    if (r->loadState != LoadState::Ready) {
        res.error = tr("Il file non è pronto per il salvataggio (caricamento non completato o non riuscito).");
        return res;
    }

    // I4 (#8): vieta salvataggio se la decodifica aveva byte invalidi
    if (r->decodeLossy) {
        res.needsEncodingChoice = true;
        res.error = tr("Il file contiene byte non UTF-8: scegli una codifica compatibile (es. Windows-1252) prima di salvare.");
        return res;
    }

    QString targetPath = explicitTargetPath.isEmpty()
                             ? r->filePath
                             : appendDefaultExtensionIfMissing(explicitTargetPath, r->languageId);
    if (targetPath.isEmpty()) {
        res.error = tr("Percorso di destinazione mancante.");
        return res;
    }
    const QString finalAbs = QFileInfo(targetPath).absoluteFilePath();
    res.finalTargetPath = finalAbs;

    const bool isNewOrDifferentTarget =
        r->filePath.isEmpty() || canonicalizePath(finalAbs) != r->filePath;

    // I6 (#2): Salva con nome / nuovo percorso su file esistente richiede conferma esplicita sul percorso finale
    if (isNewOrDifferentTarget && QFileInfo::exists(finalAbs) && !allowOverwriteNewPath) {
        res.needsOverwriteConfirm = true;
        return res;
    }

    // I5 (#11) + N1 (c1.sh): verifica DiskVersion esatta rispetto alla BASE prima di sovrascrivere!
    if (!isNewOrDifferentTarget && QFileInfo::exists(finalAbs)) {
        DiskVersion curDisk;
        QString readErr;
        if (!DiskVersion::readFromFile(finalAbs, curDisk, &readErr)) {
            // #11: MAI saltare il controllo e raggiungere QSaveFile se il file esiste ma non è leggibile!
            res.needsSaveAs = true;
            res.error = tr("Impossibile leggere «%1» per verificare eventuali modifiche esterne: %2\n"
                           "Usa «Salva con nome…» per salvare in un altro percorso.")
                            .arg(QFileInfo(finalAbs).fileName(), readErr);
            return res;
        }

        // #8: se bozza legacy senza formato noto, eredita codifica/BOM/EOL reali dal disco SOLO se UTF-8 valido!
        // Se il disco è non-UTF-8 (es. Windows-1252), richiede scelta esplicita prima di scrivere!
        if (!r->hasFormatMeta) {
            const DecodedText diskDec = decodeBytes(curDisk.rawBytes);
            r->eol = diskDec.eol;
            if (!diskDec.lossy) {
                r->encoding = diskDec.encoding;
                r->hasBom = diskDec.hasBom;
                r->hasFormatMeta = true;
            } else {
                res.needsEncodingChoice = true;
                res.error = tr("La codifica originale del file non è UTF-8 (es. Windows-1252): "
                               "scegli la codifica prima di salvare la bozza recuperata.");
                return res;
            }
        }

        bool changedFromBase = false;
        if (r->hasBaseDiskVersion && r->baseDiskVersion.valid()) {
            // Confronta sempre con la versione di BASE (cattura sia modifiche esterne durante la sessione
            // sia modifiche esterne avvenute mentre Lesto era chiuso/crashato -> N1 / c1.sh!)
            changedFromBase = (curDisk.sha256 != r->baseDiskVersion.sha256);
        } else if (r->hasRecoveredDraft || r->needsBaseVerification || r->externalConflict) {
            // Bozza legacy senza versione di base su file esistente -> verifica obbligatoria!
            changedFromBase = true;
        }

        if (changedFromBase || r->externalConflict || r->needsBaseVerification) {
            const bool matchesConfirmed =
                confirmedDiskOverwrite.has_value() && curDisk.sameContentAndStat(*confirmedDiskOverwrite);
            if (!matchesConfirmed) {
                r->diskVersion = curDisk.metadataOnly();
                r->externalConflict = true;
                res.needsConflictPrompt = true;
                res.latestDisk = r->diskVersion;
                return res;
            }
        }
    }

    // I4 (#8): ricodifica preservando codifica, BOM ed EOL originali
    bool encLossy = false;
    const QByteArray encoded = encodeText(r->editor->text(), r->encoding, r->hasBom, r->eol, &encLossy);
    if (encLossy) {
        res.needsEncodingChoice = true;
        res.error = tr("Il testo contiene caratteri non rappresentabili in %1.")
                        .arg(encodingLabel(r->encoding, r->hasBom));
        return res;
    }

    const QString oldCanon = r->filePath;
    if (!oldCanon.isEmpty())
        unwatchFile(oldCanon);
    unwatchFile(finalAbs);

    QSaveFile out(finalAbs);
    if (!out.open(QIODevice::WriteOnly) || out.write(encoded) != encoded.size() || !out.commit()) {
        res.error = tr("Impossibile salvare %1: %2").arg(finalAbs, out.errorString());
        if (!oldCanon.isEmpty())
            watchFile(oldCanon);
        return res;
    }

    const QString prevFilePath = r->filePath;
    const QString newCanon = canonicalizePath(finalAbs);
    const QByteArray committedHash = QCryptographicHash::hash(encoded, QCryptographicHash::Sha256).toHex();
    if (m_afterSaveCommitHookForTest)
        m_afterSaveCommitHookForTest(newCanon);

    r->filePath = newCanon;
    r->conflictRecoveryTitle.clear();
    r->isPreview = false;
    r->externalConflict = false;
    r->needsBaseVerification = false;
    r->hasRecoveredDraft = false;
    r->draftPersistFailed = false;
    r->lastDraftError.clear();

    // Base sempre derivata dai byte `encoded` effettivamente scritti da noi!
    // Se un altro processo ha sovrascritto il file prima della rilettura, segnala subito modifica esterna!
    DiskVersion committedBase;
    committedBase.size = encoded.size();
    committedBase.sha256 = committedHash;

    DiskVersion writtenDisk;
    if (DiskVersion::readFromFile(newCanon, writtenDisk)) {
        r->diskVersion = writtenDisk.metadataOnly();
        if (writtenDisk.sha256 == committedHash) {
            r->baseDiskVersion = r->diskVersion;
            r->hasBaseDiskVersion = true;
        } else {
            r->baseDiskVersion = committedBase;
            r->hasBaseDiskVersion = true;
            r->externalConflict = true;
            r->needsBaseVerification = true;
        }
    } else {
        r->baseDiskVersion = committedBase;
        r->diskVersion = committedBase;
        r->hasBaseDiskVersion = true;
    }

    r->editor->setModified(false);
    // Nota: ordine argomenti corretto (instanceId, draftId)!
    removeDraftSafe(r);
    watchFile(newCanon);

    res.ok = true;
    res.finalTargetPath = newCanon;
    res.latestDisk = r->diskVersion;
    emit documentTitleChanged(id);
    emit documentFormatChanged(id);
    if (prevFilePath != newCanon)
        emit documentRenamed(id, prevFilePath, newCanon);
    emit documentSaved(id, newCanon);
    if (r->externalConflict)
        emit documentConflict(id, r->diskVersion);
    return res;
}

bool DocumentController::reloadFromDisk(DocumentId id)
{
    DocumentRecord *r = record(id);
    if (!r || !r->editor || r->filePath.isEmpty())
        return false;
    DiskVersion disk;
    QString err;
    if (!DiskVersion::readFromFile(r->filePath, disk, &err)) {
        emit documentLoadFailed(id, err);
        return false;
    }
    if (hasBinaryContent(disk.rawBytes) && !r->forceReadOnly) {
        convertTextTabToBinary(id, disk.size);
        return true;
    }
    const auto forcedEnc = (r->encoding == TextEncoding::Windows1252 || r->encoding == TextEncoding::Latin1)
                               ? std::optional<TextEncoding>(r->encoding)
                               : std::nullopt;
    DecodedText dec;
    QByteArray fastUtf8Buf;
    const bool fastUtf8 = tryFastUtf8Decode(disk.rawBytes, forcedEnc, dec, fastUtf8Buf);
    if (!fastUtf8)
        dec = decodeBytes(disk.rawBytes, forcedEnc);
    int line = 0, col = 0;
    r->editor->getCursorPosition(&line, &col);
    r->diskVersion = disk.metadataOnly();
    r->baseDiskVersion = r->diskVersion;
    r->hasBaseDiskVersion = true;
    r->needsBaseVerification = false;
    r->encoding = dec.encoding;
    r->hasBom = dec.hasBom;
    r->eol = dec.eol;
    r->hasFormatMeta = true;
    r->decodeLossy = dec.lossy;
    r->externalConflict = false;
    r->hasRecoveredDraft = false;
    r->draftPersistFailed = false;
    r->lastDraftError.clear();
    r->loadState = LoadState::Ready;
    r->editor->setReadOnly(dec.lossy);
    {
        const bool prevSup = m_suppressEditSignals;
        m_suppressEditSignals = true;
        if (fastUtf8)
            r->editor->setUtf8Text(fastUtf8Buf);
        else
            r->editor->setUtf8Text(toDisplayText(dec).toUtf8());
        r->editor->setModified(false);
        r->editor->setCursorPosition(qMin(line, qMax(0, r->editor->lines() - 1)), col);
        m_suppressEditSignals = prevSup;
    }
    removeDraftSafe(r);
    emit documentFormatChanged(id);
    emit documentTitleChanged(id);
    return true;
}

bool DocumentController::reopenWithEncoding(DocumentId id, TextEncoding enc, bool discardUnsavedConfirmed)
{
    DocumentRecord *r = record(id);
    if (!r || r->kind != DocumentKind::Text || r->forceReadOnly || !r->editor || r->filePath.isEmpty())
        return false;
    // N2 (c2.sh): NON scarta MAI modifiche non salvate o bozze recuperate senza conferma esplicita!
    if ((r->editor->isModified() || r->hasRecoveredDraft) && !discardUnsavedConfirmed)
        return false;

    DiskVersion disk;
    QString err;
    if (!DiskVersion::readFromFile(r->filePath, disk, &err)) {
        emit documentLoadFailed(id, err);
        return false;
    }
    DecodedText dec;
    QByteArray fastUtf8Buf;
    const bool fastUtf8 = tryFastUtf8Decode(disk.rawBytes, enc, dec, fastUtf8Buf);
    if (!fastUtf8)
        dec = decodeBytes(disk.rawBytes, enc);
    r->diskVersion = disk.metadataOnly();
    r->baseDiskVersion = r->diskVersion;
    r->hasBaseDiskVersion = true;
    r->needsBaseVerification = false;
    r->encoding = dec.encoding;
    r->hasBom = dec.hasBom;
    r->eol = dec.eol;
    r->hasFormatMeta = true;
    r->decodeLossy = dec.lossy;
    r->externalConflict = false;
    r->hasRecoveredDraft = false;
    r->loadState = LoadState::Ready;
    r->editor->setReadOnly(dec.lossy);
    {
        const bool prevSup = m_suppressEditSignals;
        m_suppressEditSignals = true;
        if (fastUtf8)
            r->editor->setUtf8Text(fastUtf8Buf);
        else
            r->editor->setUtf8Text(toDisplayText(dec).toUtf8());
        r->editor->setModified(false);
        m_suppressEditSignals = prevSup;
    }
    removeDraftSafe(r);
    emit documentFormatChanged(id);
    emit documentTitleChanged(id);
    return !dec.lossy;
}

bool DocumentController::setBufferEncoding(DocumentId id, TextEncoding enc, bool hasBom)
{
    DocumentRecord *r = record(id);
    if (!r || !r->editor)
        return false;
    r->encoding = enc;
    r->hasBom = hasBom;
    r->hasFormatMeta = true;
    r->decodeLossy = false;
    if (r->loadState == LoadState::Ready)
        r->editor->setReadOnly(false);
    if (r->editor->isModified() || r->hasRecoveredDraft)
        persistDraftFor(id);
    emit documentFormatChanged(id);
    emit documentTitleChanged(id);
    return true;
}

QString DocumentController::decodeDiskBytesForDiff(DocumentId id, const QByteArray &raw) const
{
    const DocumentRecord *r = record(id);
    if (!r)
        return QString::fromUtf8(raw);
    const auto forcedEnc = (r->encoding == TextEncoding::Windows1252 || r->encoding == TextEncoding::Latin1)
                               ? std::optional<TextEncoding>(r->encoding)
                               : std::nullopt;
    return decodeBytes(raw, forcedEnc).text;
}

bool DocumentController::onPathRenamed(const QString &oldPath, const QString &newPath)
{
    const QString oldAbs = QFileInfo(oldPath).absoluteFilePath();
    const QString oldCanon = canonicalizePath(oldAbs);
    const QString newAbs = QFileInfo(newPath).absoluteFilePath();
    const QString newCanonRoot = canonicalizePath(newAbs);
    bool anyRenamed = false;

    for (DocumentId id : m_order) {
        DocumentRecord *r = m_records.value(id);
        if (!r || r->filePath.isEmpty())
            continue;
        QString updated;
        const QString recAbs = QFileInfo(r->filePath).absoluteFilePath();
        if (r->filePath == oldCanon || r->filePath == oldAbs || recAbs == oldCanon || recAbs == oldAbs) {
            updated = newCanonRoot;
        } else if (r->filePath.startsWith(oldCanon + QLatin1Char('/'))) {
            updated = newCanonRoot + r->filePath.mid(oldCanon.size());
        } else if (r->filePath.startsWith(oldAbs + QLatin1Char('/'))) {
            updated = newCanonRoot + r->filePath.mid(oldAbs.size());
        }
        if (updated.isEmpty())
            continue;

        const QString prevPath = r->filePath;
        unwatchFile(prevPath);
        r->filePath = updated;

        if (r->kind == DocumentKind::Pdf) {
            if (auto *pdfTab = qobject_cast<PdfDocumentTab *>(r->customWidget.data()))
                pdfTab->setFilePath(updated);
        } else if (r->kind == DocumentKind::Image) {
            if (auto *imgTab = qobject_cast<ImageDocumentTab *>(r->customWidget.data()))
                imgTab->setFilePath(updated);
        } else if (r->kind == DocumentKind::Binary) {
            if (auto *binW = qobject_cast<BinaryFilePlaceholder *>(r->customWidget.data()))
                binW->setFilePath(updated);
        } else if (r->loadState == LoadState::Loading) {
            // N9: se la scheda era ancora in caricamento, incrementa generazione e riavvia lettura sul nuovo percorso!
            ++r->loadGen;
            startAsyncRead(id, r->ownerProjectDir, 0, 0);
        } else {
            watchFile(updated);
        }

        // #13: aggiorna immediatamente metadati bozza; se saveDraft fallisce, registra mappa fallback
        // legata alla generazione REALE persistita nei metadati su disco (che loadDraftFromMeta legge)!
        if (r->editor && (r->editor->isModified() || r->hasRecoveredDraft)) {
            const quint64 prevGen = r->lastPersistedDraftGen;
            if (!persistDraftFor(id)) {
                if (prevGen > 0)
                    SessionManager::recordRenameFallback(m_instanceId, r->draftId, prevGen, prevPath, updated);
            } else if (prevGen > 0) {
                SessionManager::retireRenameFallback(m_instanceId, r->draftId, prevGen);
            }
        }

        emit documentTitleChanged(id);
        emit documentRenamed(id, prevPath, updated);
        anyRenamed = true;
    }
    return anyRenamed;
}

void DocumentController::onPathDeleted(const QString &absPath)
{
    const QString norm = QFileInfo(absPath).absoluteFilePath();
    const QString canon = canonicalizePath(norm);
    for (DocumentId id : m_order) {
        DocumentRecord *r = m_records.value(id);
        if (!r || r->filePath.isEmpty())
            continue;
        if (r->filePath == canon || r->filePath == norm ||
            r->filePath.startsWith(canon + QLatin1Char('/')) ||
            r->filePath.startsWith(norm + QLatin1Char('/')))
            unwatchFile(r->filePath);
    }
}

void DocumentController::closeDocument(DocumentId id, bool discardDraft)
{
    DocumentRecord *r = m_records.value(id, nullptr);
    if (!r)
        return;
    const QString oldPath = r->filePath;
    const QString langId = r->languageId;
    const ProjectId ownerId = r->ownerProjectId;
    emit documentClosing(id, oldPath, langId, ownerId);

    if (!oldPath.isEmpty())
        unwatchFile(oldPath);
    if (discardDraft && !r->draftId.isEmpty()) {
        ++r->draftEpoch;
        if (m_inFlightDraftIds.contains(id)) {
            if (m_draftCancelState) {
                QMutexLocker lk(&m_draftCancelState->mu);
                m_draftCancelState->cancelledDraftIds.insert(r->draftId);
            }
            m_deferredDraftRemovals.insert(r->draftId);
        } else {
            SessionManager::removeDraft(m_instanceId, r->draftId);
        }
    }

    m_records.remove(id);
    m_order.removeAll(id);
    if (r->editor) {
        m_widgetToId.remove(r->editor);
        delete r->editor;
    }
    if (r->customWidget) {
        m_widgetToId.remove(r->customWidget);
        delete r->customWidget;
    }
    delete r;
}

void DocumentController::waitPendingDraftSaves()
{
    if (m_draftJobActive) {
        m_draftPool.waitForDone();
        m_draftJobActive = false;
        m_inFlightDraftIds.clear();
    }
}

void DocumentController::removeDraftSafe(DocumentRecord *r)
{
    if (!r)
        return;
    if (m_inFlightDraftIds.contains(r->id))
        waitPendingDraftSaves();
    ++r->draftEpoch;
    r->lastPersistedDraftGen = 0;
    r->lastDraftSavedRev = ~0ULL;
    r->lastDraftSavedPath.clear();
    r->lastDraftSavedLang.clear();
    if (!r->draftId.isEmpty())
        SessionManager::removeDraft(m_instanceId, r->draftId);
}

void DocumentController::finalizeDraftsForExit(const QVector<DocumentId> &discardedIds)
{
    m_draftTimer.stop();
    m_draftMaxWaitTimer.stop();
    m_draftRetryTimer.stop();
    m_draftReschedulePending = false;

    QStringList toRemove;
    for (DocumentId id : discardedIds) {
        if (DocumentRecord *r = record(id)) {
            ++r->draftEpoch;
            if (!r->draftId.isEmpty())
                toRemove.push_back(r->draftId);
        }
    }
    if (m_draftCancelState) {
        QMutexLocker lk(&m_draftCancelState->mu);
        m_draftCancelState->abortAll = true;
        for (const QString &draftId : std::as_const(toRemove))
            m_draftCancelState->cancelledDraftIds.insert(draftId);
    }
    // Sincronizza con qualunque worker attivo PRIMA di eliminare le bozze e deregistrare l'istanza!
    waitPendingDraftSaves();

    for (const QString &draftId : std::as_const(toRemove))
        SessionManager::removeDraft(m_instanceId, draftId);
    for (const QString &draftId : std::as_const(m_deferredDraftRemovals))
        SessionManager::removeDraft(m_instanceId, draftId);
    m_deferredDraftRemovals.clear();
    if (m_draftCancelState) {
        QMutexLocker lk(&m_draftCancelState->mu);
        m_draftCancelState->cancelledDraftIds.clear();
    }
}

bool DocumentController::needsDraftSave(const DocumentRecord *r, bool checkChanged) const
{
    if (!r || r->kind != DocumentKind::Text || r->forceReadOnly || !r->editor)
        return false;
    if (!r->editor->isModified() && !r->hasRecoveredDraft && !(r->filePath.isEmpty() && r->editor->length() > 0))
        return false;
    if (!checkChanged || r->draftPersistFailed)
        return true;
    return r->editor->revision() != r->lastDraftSavedRev || r->filePath != r->lastDraftSavedPath ||
           r->languageId != r->lastDraftSavedLang;
}

bool DocumentController::buildDraftSnapshot(const DocumentRecord *r, RecoveredDraft &d) const
{
    if (!r || !r->editor)
        return false;
    int line = 0, col = 0;
    r->editor->getCursorPosition(&line, &col);
    d = RecoveredDraft{};
    d.instanceId = m_instanceId;
    d.draftId = r->draftId;
    d.originInstanceId = r->originInstanceId;
    d.originDraftId = r->originDraftId;
    d.projectDir = r->ownerProjectDir;
    d.filePath = r->filePath;
    d.languageId = r->languageId;
    d.content = r->editor->utf8Text();
    d.cursorLine = line;
    d.cursorCol = col;

    // #8, N2: persiste codifica, BOM ed EOL
    d.hasFormatMeta = r->hasFormatMeta;
    d.encodingName = encodingToName(r->encoding);
    d.hasBom = r->hasBom;
    d.eolName = eolToName(r->eol);

    // N1 (c1.sh): persiste la versione di base su disco (MAI la versione corrente esterna non verificata!)
    if (r->hasBaseDiskVersion && r->baseDiskVersion.valid()) {
        d.hasBaseDiskVersion = true;
        d.baseDiskSha256 = r->baseDiskVersion.sha256;
        d.baseDiskSize = r->baseDiskVersion.size;
        d.baseDiskMtimeNs = r->baseDiskVersion.mtimeNs;
    }
    return true;
}

void DocumentController::applyDraftPersistOutcome(DocumentId id,
                                                  quint64 epoch,
                                                  quint64 rev,
                                                  const QString &path,
                                                  const QString &lang,
                                                  bool ok,
                                                  quint64 savedGen)
{
    DocumentRecord *r = record(id);
    if (!r || r->draftEpoch != epoch)
        return;
    if (!ok) {
        r->draftPersistFailed = true;
        r->lastDraftError = tr("Impossibile salvare la bozza di recupero su disco: verifica spazio o permessi.");
        emit draftPersistenceFailed(id, r->lastDraftError);
        if (!m_draftRetryTimer.isActive())
            m_draftRetryTimer.start();
        return;
    }
    if (savedGen > 0) {
        if (r->lastPersistedDraftGen > 0 && r->lastPersistedDraftGen != savedGen)
            SessionManager::retireRenameFallback(m_instanceId, r->draftId, r->lastPersistedDraftGen);
        r->lastPersistedDraftGen = savedGen;
    }
    r->lastDraftSavedRev = rev;
    r->lastDraftSavedPath = path;
    r->lastDraftSavedLang = lang;
    if (r->draftPersistFailed) {
        r->draftPersistFailed = false;
        r->lastDraftError.clear();
        emit draftPersistenceRecovered(id);
    }
}

void DocumentController::scheduleDraftAutosave()
{
    m_draftTimer.start();
    // #12: avvia max-wait 5 s una sola volta finché non viene eseguito flushDraftsAsync()
    if (!m_draftMaxWaitTimer.isActive())
        m_draftMaxWaitTimer.start();
}

void DocumentController::flushDraftsAsync()
{
    m_draftTimer.stop();
    m_draftMaxWaitTimer.stop();
    if (m_draftJobActive) {
        m_draftReschedulePending = true;
        return;
    }

    struct PendingTask {
        DocumentId id = 0;
        quint64 epoch = 0;
        quint64 rev = 0;
        QString path;
        QString lang;
        RecoveredDraft draft;
    };
    QVector<PendingTask> tasks;
    for (DocumentId id : m_order) {
        DocumentRecord *r = record(id);
        if (!needsDraftSave(r, true))
            continue;
        PendingTask t;
        t.id = id;
        t.epoch = r->draftEpoch;
        t.rev = r->editor->revision();
        t.path = r->filePath;
        t.lang = r->languageId;
        if (buildDraftSnapshot(r, t.draft))
            tasks.push_back(std::move(t));
    }
    if (tasks.isEmpty()) {
        bool anyFailed = false;
        for (DocumentId id : m_order)
            if (const DocumentRecord *r = record(id); r && r->draftPersistFailed)
                anyFailed = true;
        if (!anyFailed)
            m_draftRetryTimer.stop();
        return;
    }

    m_draftJobActive = true;
    m_draftReschedulePending = false;
    m_inFlightDraftIds.clear();
    for (const PendingTask &t : std::as_const(tasks))
        m_inFlightDraftIds.insert(t.id);
    const int workerDelayMs = m_draftWorkerDelayMs;
    const auto cancelState = m_draftCancelState;
    QPointer<DocumentController> guard(this);
    m_draftPool.start([guard, workerDelayMs, cancelState, tasks = std::move(tasks)]() mutable {
        struct Outcome {
            DocumentId id = 0;
            quint64 epoch = 0;
            quint64 rev = 0;
            QString path;
            QString lang;
            bool ok = false;
            bool skipped = false;
            quint64 savedGen = 0;
        };
        QVector<Outcome> outcomes;
        outcomes.reserve(tasks.size());
        auto isCancelled = [&](const QString &draftId) {
            if (!cancelState)
                return false;
            QMutexLocker lk(&cancelState->mu);
            return cancelState->abortAll || cancelState->cancelledDraftIds.contains(draftId);
        };
        for (const PendingTask &t : tasks) {
            if (isCancelled(t.draft.draftId)) {
                outcomes.push_back({t.id, t.epoch, t.rev, t.path, t.lang, true, true, 0});
                continue;
            }
            if (workerDelayMs > 0)
                QThread::msleep(static_cast<unsigned long>(workerDelayMs));
            if (isCancelled(t.draft.draftId)) {
                outcomes.push_back({t.id, t.epoch, t.rev, t.path, t.lang, true, true, 0});
                continue;
            }
            quint64 savedGen = 0;
            const bool ok = SessionManager::saveDraft(t.draft, &savedGen);
            outcomes.push_back({t.id, t.epoch, t.rev, t.path, t.lang, ok, false, savedGen});
        }
        QMetaObject::invokeMethod(
            guard,
            [guard, outcomes = std::move(outcomes)] {
                if (!guard)
                    return;
                guard->m_draftJobActive = false;
                guard->m_inFlightDraftIds.clear();
                if (!guard->m_deferredDraftRemovals.isEmpty()) {
                    const auto toDel = guard->m_deferredDraftRemovals;
                    guard->m_deferredDraftRemovals.clear();
                    for (const QString &draftId : toDel) {
                        SessionManager::removeDraft(guard->m_instanceId, draftId);
                        if (guard->m_draftCancelState) {
                            QMutexLocker lk(&guard->m_draftCancelState->mu);
                            guard->m_draftCancelState->cancelledDraftIds.remove(draftId);
                        }
                    }
                }
                bool allOk = true;
                for (const Outcome &o : outcomes) {
                    if (o.skipped)
                        continue;
                    if (!o.ok)
                        allOk = false;
                    guard->applyDraftPersistOutcome(o.id, o.epoch, o.rev, o.path, o.lang, o.ok, o.savedGen);
                }
                if (allOk) {
                    bool anyStillFailed = false;
                    for (DocumentId id : guard->m_order)
                        if (const DocumentRecord *r = guard->record(id); r && r->draftPersistFailed)
                            anyStillFailed = true;
                    if (!anyStillFailed)
                        guard->m_draftRetryTimer.stop();
                } else if (!guard->m_draftRetryTimer.isActive()) {
                    guard->m_draftRetryTimer.start();
                }
                if (guard->m_draftReschedulePending) {
                    guard->m_draftReschedulePending = false;
                    guard->scheduleDraftAutosave();
                }
            },
            Qt::QueuedConnection);
    });
}

bool DocumentController::persistDraftFor(DocumentId id)
{
    waitPendingDraftSaves();
    DocumentRecord *r = record(id);
    if (!needsDraftSave(r, false))
        return true;
    RecoveredDraft d;
    if (!buildDraftSnapshot(r, d))
        return true;
    const quint64 epoch = r->draftEpoch;
    const quint64 rev = r->editor->revision();
    const QString path = r->filePath;
    const QString lang = r->languageId;
    quint64 savedGen = 0;
    const bool ok = SessionManager::saveDraft(d, &savedGen);
    applyDraftPersistOutcome(id, epoch, rev, path, lang, ok, savedGen);
    return ok;
}

bool DocumentController::flushDrafts()
{
    m_draftTimer.stop();
    m_draftMaxWaitTimer.stop();
    waitPendingDraftSaves();
    bool allOk = true;
    for (DocumentId id : m_order) {
        if (!persistDraftFor(id))
            allOk = false;
    }
    if (allOk)
        m_draftRetryTimer.stop();
    else if (!m_draftRetryTimer.isActive())
        m_draftRetryTimer.start();
    return allOk;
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
    // Ri-aggiunge il watch dopo eventuali rename atomici esterni
    watchFile(path);

    DiskVersion curDisk;
    if (!DiskVersion::readFromFile(path, curDisk))
        return;
    if (r->diskVersion.valid() && curDisk.sameContentAndStat(r->diskVersion))
        return;

    if (!r->editor->isModified() && !r->hasRecoveredDraft) {
        // Riclassifica anche su reload: un file diventato binario su disco non deve mai diventare testo salvabile!
        if (hasBinaryContent(curDisk.rawBytes)) {
            if (!r->forceReadOnly) {
                convertTextTabToBinary(id, curDisk.size);
                return;
            }
            QString safeText = toDisplayText(decodeBytes(curDisk.rawBytes));
            safeText.replace(QChar(0), QChar(0x2400));
            const bool prevSup = m_suppressEditSignals;
            m_suppressEditSignals = true;
            r->diskVersion = curDisk.metadataOnly();
            r->editor->setReadOnly(true);
            r->editor->setUtf8Text(safeText.toUtf8());
            r->editor->setModified(false);
            m_suppressEditSignals = prevSup;
            emit documentTitleChanged(id);
            return;
        }
        // Nessuna modifica locale: ricarica pulitamente preservando codifica, EOL e cursore
        int line = 0, col = 0;
        r->editor->getCursorPosition(&line, &col);
        const auto forcedEnc = (r->encoding == TextEncoding::Windows1252 || r->encoding == TextEncoding::Latin1)
                                   ? std::optional<TextEncoding>(r->encoding)
                                   : std::nullopt;
        DecodedText dec;
        QByteArray fastUtf8Buf;
        const bool fastUtf8 = tryFastUtf8Decode(curDisk.rawBytes, forcedEnc, dec, fastUtf8Buf);
        if (!fastUtf8)
            dec = decodeBytes(curDisk.rawBytes, forcedEnc);
        r->diskVersion = curDisk.metadataOnly();
        r->baseDiskVersion = r->diskVersion;
        r->hasBaseDiskVersion = true;
        r->encoding = dec.encoding;
        r->hasBom = dec.hasBom;
        r->eol = dec.eol;
        r->hasFormatMeta = true;
        r->decodeLossy = dec.lossy;
        r->editor->setReadOnly(dec.lossy);
        {
            const bool prevSup = m_suppressEditSignals;
            m_suppressEditSignals = true;
            if (fastUtf8)
                r->editor->setUtf8Text(fastUtf8Buf);
            else
                r->editor->setUtf8Text(toDisplayText(dec).toUtf8());
            r->editor->setModified(false);
            r->editor->setCursorPosition(qMin(line, qMax(0, r->editor->lines() - 1)), col);
            m_suppressEditSignals = prevSup;
        }
        if (dec.lossy)
            emit documentDecodeIssue(id, tr("«%1» contiene ora byte non UTF-8.").arg(QFileInfo(path).fileName()));
        emit documentFormatChanged(id);
        emit documentTitleChanged(id);
        return;
    }

    r->diskVersion = curDisk.metadataOnly();
    r->externalConflict = true;
    emit documentConflict(id, r->diskVersion);
}

void DocumentController::closeCleanDocumentsOfOtherProjects(ProjectId keepProjectId)
{
    const QVector<DocumentId> ids = m_order;
    for (DocumentId id : ids) {
        DocumentRecord *r = record(id);
        if (!r || r->ownerProjectId == keepProjectId)
            continue;
        const bool dirty = r->editor && (r->editor->isModified() || r->hasRecoveredDraft);
        if (!dirty)
            closeDocument(id, true);
    }
}
