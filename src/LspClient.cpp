#include "LspClient.h"

#include "LanguageProfile.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QUrl>

// ------------------------------------------------------------------ Codec UTF-8 <-> UTF-16 / UTF-8

namespace LspPositionCodec {

int utf8ByteToLspChar(const QByteArray &utf8Line, int byteOffset, Encoding enc)
{
    const int clamped = qBound(0, byteOffset, int(utf8Line.size()));
    if (enc == Encoding::Utf8)
        return clamped;
    // QString in Qt è codificata in UTF-16: .size() conta esattamente le unità di codice UTF-16 (surrogati inclusi).
    return QString::fromUtf8(utf8Line.constData(), clamped).size();
}

int lspCharToUtf8Byte(const QByteArray &utf8Line, int lspChar, Encoding enc)
{
    if (lspChar <= 0)
        return 0;
    if (enc == Encoding::Utf8)
        return qMin(lspChar, int(utf8Line.size()));
    const QString s = QString::fromUtf8(utf8Line);
    const int clamped = qMin(lspChar, int(s.size()));
    return int(s.left(clamped).toUtf8().size());
}

} // namespace LspPositionCodec

// ------------------------------------------------------------------ LspClient

LspClient::LspClient(QString langId, QString rootDir, QObject *parent)
    : QObject(parent), m_langId(std::move(langId)), m_rootDir(QDir(rootDir).absolutePath())
{
}

LspClient::~LspClient()
{
    shutdown();
}

QString LspClient::filePathToUri(const QString &absPath)
{
    return QUrl::fromLocalFile(QFileInfo(absPath).absoluteFilePath()).toString(QUrl::FullyEncoded);
}

QString LspClient::uriToFilePath(const QString &uri)
{
    return QUrl(uri).toLocalFile();
}

bool LspClient::isRunning() const
{
    return m_proc && m_proc->state() != QProcess::NotRunning;
}

bool LspClient::start(const QString &program, const QStringList &args)
{
    if (isRunning())
        return true;

    m_proc = new QProcess(this);
    m_proc->setWorkingDirectory(m_rootDir);
    m_proc->setProgram(program);
    m_proc->setArguments(args);
    m_proc->setProcessChannelMode(QProcess::SeparateChannels);
    m_readBuf.clear();
    m_stderrBuf.clear();

    connect(m_proc, &QProcess::readyReadStandardOutput, this, &LspClient::onStdoutReady);
    // #23: drena sempre stderr in un buffer circolare <= 64 KiB (previene deadlock pipe e OOM!)
    connect(m_proc, &QProcess::readyReadStandardError, this, &LspClient::onStderrReady);
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart) {
            m_initialized = false;
            clearDocumentCache();
            m_queuedOpens.clear();
            if (m_proc) {
                m_proc->deleteLater();
                m_proc = nullptr;
            }
            emit serverExited(127);
        }
    });
    connect(m_proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        m_initialized = false;
        clearDocumentCache();
        m_queuedOpens.clear();
        emit serverExited(code);
    });

    // Avvio 100% asincrono: invia 'initialize' sul segnale started (nessun waitForStarted nel thread grafico!)
    connect(m_proc, &QProcess::started, this, [this] {
        QJsonObject textDocCaps{
            {QStringLiteral("synchronization"), QJsonObject{{QStringLiteral("didSave"), true}}},
            {QStringLiteral("completion"),
             QJsonObject{{QStringLiteral("completionItem"), QJsonObject{{QStringLiteral("snippetSupport"), false}}}}},
            {QStringLiteral("hover"),
             QJsonObject{{QStringLiteral("contentFormat"), QJsonArray{QStringLiteral("plaintext")}}}},
            {QStringLiteral("publishDiagnostics"), QJsonObject{{QStringLiteral("relatedInformation"), false}}},
        };
        QJsonObject generalCaps{
            {QStringLiteral("positionEncodings"), QJsonArray{QStringLiteral("utf-16"), QStringLiteral("utf-8")}},
        };
        QJsonObject workspaceCaps{
            {QStringLiteral("configuration"), true},
            {QStringLiteral("workspaceFolders"), true},
        };
        const QString rootUri = filePathToUri(m_rootDir);
        const QString rootName = QFileInfo(m_rootDir).fileName().isEmpty() ? m_rootDir : QFileInfo(m_rootDir).fileName();
        QJsonObject initParams{
            {QStringLiteral("processId"), qint64(QCoreApplication::applicationPid())},
            {QStringLiteral("rootUri"), rootUri},
            {QStringLiteral("rootPath"), m_rootDir},
            {QStringLiteral("workspaceFolders"),
             QJsonArray{QJsonObject{{QStringLiteral("uri"), rootUri}, {QStringLiteral("name"), rootName}}}},
            {QStringLiteral("capabilities"),
             QJsonObject{{QStringLiteral("textDocument"), textDocCaps},
                         {QStringLiteral("workspace"), workspaceCaps},
                         {QStringLiteral("general"), generalCaps}}},
        };

        // Spec §6: evita che Lesto e TexLab lancino due compilazioni sullo stesso evento!
        if (m_langId == QLatin1String("latex")) {
            initParams.insert(
                QStringLiteral("initializationOptions"),
                QJsonObject{{QStringLiteral("texlab"),
                             QJsonObject{{QStringLiteral("build"), QJsonObject{{QStringLiteral("onSave"), false}}},
                                         {QStringLiteral("chktex"),
                                          QJsonObject{{QStringLiteral("onOpenAndSave"), false},
                                                      {QStringLiteral("onEdit"), false}}}}}});
        }

        PendingRequest meta;
        meta.kind = PendingRequest::Initialize;
        sendRequest(QStringLiteral("initialize"), initParams, meta);
    });

    m_proc->start();
    return true;
}

void LspClient::shutdown()
{
    clearDocumentCache();
    m_queuedOpens.clear();
    m_readBuf.clear();
    m_readBuf.squeeze();
    if (!m_proc)
        return;
    QProcess *p = m_proc;
    m_proc = nullptr;
    const bool wasInit = m_initialized;
    m_initialized = false;
    m_pending.clear();

    p->disconnect(this);
    if (p->state() == QProcess::NotRunning) {
        p->deleteLater();
        return;
    }

    if (wasInit) {
        const QByteArray shutPayload = QJsonDocument(QJsonObject{
                                                         {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                                         {QStringLiteral("id"), m_nextId++},
                                                         {QStringLiteral("method"), QStringLiteral("shutdown")},
                                                         {QStringLiteral("params"), QJsonObject{}},
                                                     })
                                           .toJson(QJsonDocument::Compact);
        const QByteArray exitPayload = QJsonDocument(QJsonObject{
                                                         {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                                         {QStringLiteral("method"), QStringLiteral("exit")},
                                                         {QStringLiteral("params"), QJsonObject{}},
                                                     })
                                           .toJson(QJsonDocument::Compact);
        p->write("Content-Length: " + QByteArray::number(shutPayload.size()) + "\r\n\r\n" + shutPayload);
        p->write("Content-Length: " + QByteArray::number(exitPayload.size()) + "\r\n\r\n" + exitPayload);
        p->closeWriteChannel();
    }

    // Chiusura 100% asincrona (nessun waitForFinished nel thread grafico!):
    // se il processo resta vivo dopo 250 ms invia terminate(), dopo altri 250 ms invia kill().
    if (QCoreApplication::closingDown()) {
        p->kill();
        p->deleteLater();
        return;
    }
    p->setParent(nullptr);
    connect(p, &QProcess::finished, p, &QObject::deleteLater);
    QTimer::singleShot(250, p, [p] {
        if (p->state() != QProcess::NotRunning) {
            p->terminate();
            QTimer::singleShot(250, p, [p] {
                if (p->state() != QProcess::NotRunning)
                    p->kill();
            });
        }
    });
}

int LspClient::sendRequest(const QString &method, const QJsonObject &params, PendingRequest meta)
{
    const int id = m_nextId++;
    m_pending.insert(id, meta);
    writeMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), id},
        {QStringLiteral("method"), method},
        {QStringLiteral("params"), params},
    });
    return id;
}

void LspClient::sendNotification(const QString &method, const QJsonObject &params)
{
    writeMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), method},
        {QStringLiteral("params"), params},
    });
}

void LspClient::writeMessage(const QJsonObject &obj)
{
    if (!isRunning())
        return;
    const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    const QByteArray header = "Content-Length: " + QByteArray::number(payload.size()) + "\r\n\r\n";
    m_proc->write(header);
    m_proc->write(payload);
}

void LspClient::onStderrReady()
{
    if (!m_proc)
        return;
    static constexpr int kMaxStderrBytes = 64 * 1024;
    const QByteArray chunk = m_proc->readAllStandardError();
    if (chunk.isEmpty())
        return;
    if (chunk.size() >= kMaxStderrBytes) {
        m_stderrBuf = chunk.right(kMaxStderrBytes);
    } else {
        m_stderrBuf.append(chunk);
        if (m_stderrBuf.size() > kMaxStderrBytes)
            m_stderrBuf = m_stderrBuf.right(kMaxStderrBytes);
    }
}

void LspClient::onStdoutReady()
{
    if (!m_proc)
        return;
    static constexpr int kMaxHeaderBytes = 16 * 1024;
    static constexpr qint64 kMaxBodyBytes = 16 * 1024 * 1024;

    m_readBuf.append(m_proc->readAllStandardOutput());
    for (;;) {
        const int sep = m_readBuf.indexOf("\r\n\r\n");
        if (sep < 0) {
            // #23: limita dimensione header stdout a 16 KiB per prevenire accumulo infinito su output malformato
            if (m_readBuf.size() > kMaxHeaderBytes) {
                m_readBuf.clear();
                emit protocolError(tr("Header LSP superiore a 16 KiB senza terminatore."));
                shutdown();
            }
            return;
        }
        if (sep > kMaxHeaderBytes) {
            m_readBuf.clear();
            emit protocolError(tr("Header LSP superiore a 16 KiB."));
            shutdown();
            return;
        }
        const QByteArray hdr = m_readBuf.left(sep);
        bool foundLen = false;
        bool parseOk = false;
        qint64 contentLen = -1;
        for (const QByteArray &line : hdr.split('\n')) {
            const QByteArray low = line.toLower();
            if (low.startsWith("content-length:")) {
                foundLen = true;
                contentLen = low.mid(15).trimmed().toLongLong(&parseOk);
                break;
            }
        }
        if (!foundLen || !parseOk || contentLen < 0 || contentLen > kMaxBodyBytes) {
            m_readBuf.clear();
            emit protocolError(tr("Content-Length LSP non valido o superiore a 16 MiB."));
            shutdown();
            return;
        }
        const qint64 bodyStart = sep + 4;
        if (m_readBuf.size() < bodyStart + contentLen)
            return; // attendi il resto del messaggio
        const QByteArray body = m_readBuf.mid(int(bodyStart), int(contentLen));
        m_readBuf.remove(0, int(bodyStart + contentLen));

        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
        if (pe.error == QJsonParseError::NoError && doc.isObject())
            handleMessage(doc.object());
    }
}

void LspClient::handleMessage(const QJsonObject &msg)
{
    const bool hasId = msg.contains(QStringLiteral("id"));
    const bool hasMethod = msg.contains(QStringLiteral("method"));
    if (hasId && !hasMethod) {
        handleResponse(msg.value(QStringLiteral("id")).toInt(), msg.value(QStringLiteral("result")));
    } else if (hasMethod && !hasId) {
        handleNotification(msg.value(QStringLiteral("method")).toString(), msg.value(QStringLiteral("params")).toObject());
    } else if (hasId && hasMethod) {
        // Richiesta server -> client (es. workspace/configuration): rispondi in modo conforme a LSP!
        const QString method = msg.value(QStringLiteral("method")).toString();
        QJsonValue reply = QJsonValue::Null;
        if (method == QLatin1String("workspace/configuration")) {
            const QJsonArray items = msg.value(QStringLiteral("params")).toObject().value(QStringLiteral("items")).toArray();
            QJsonArray arr;
            for (const QJsonValue &it : items) {
                const QString section = it.toObject().value(QStringLiteral("section")).toString();
                if (section == QLatin1String("texlab")) {
                    arr.append(QJsonObject{
                        {QStringLiteral("build"), QJsonObject{{QStringLiteral("onSave"), false}}},
                        {QStringLiteral("chktex"),
                         QJsonObject{{QStringLiteral("onOpenAndSave"), false}, {QStringLiteral("onEdit"), false}}}});
                } else {
                    arr.append(QJsonObject{});
                }
            }
            reply = arr;
        }
        writeMessage(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), msg.value(QStringLiteral("id"))},
            {QStringLiteral("result"), reply},
        });
    }
}

void LspClient::sendTexLabNoAutoBuildConfig()
{
    sendNotification(
        QStringLiteral("workspace/didChangeConfiguration"),
        QJsonObject{{QStringLiteral("settings"),
                     QJsonObject{{QStringLiteral("texlab"),
                                  QJsonObject{{QStringLiteral("build"), QJsonObject{{QStringLiteral("onSave"), false}}},
                                              {QStringLiteral("chktex"),
                                               QJsonObject{{QStringLiteral("onOpenAndSave"), false},
                                                           {QStringLiteral("onEdit"), false}}}}}}}});
}

void LspClient::handleResponse(int id, const QJsonValue &result)
{
    if (!m_pending.contains(id))
        return;
    const PendingRequest meta = m_pending.take(id);

    switch (meta.kind) {
    case PendingRequest::Initialize: {
        const QJsonObject caps = result.toObject().value(QStringLiteral("capabilities")).toObject();
        const QString enc = caps.value(QStringLiteral("positionEncoding")).toString();
        m_encoding = (enc == QLatin1String("utf-8")) ? LspPositionCodec::Encoding::Utf8
                                                     : LspPositionCodec::Encoding::Utf16;
        m_initialized = true;
        sendNotification(QStringLiteral("initialized"), QJsonObject{});
        if (m_langId == QLatin1String("latex"))
            sendTexLabNoAutoBuildConfig();

        for (const QueuedOpen &qo : m_queuedOpens)
            didOpen(qo.absPath, qo.lspLangId, qo.rev, qo.utf8Text);
        m_queuedOpens.clear();
        emit initialized();
        break;
    }

    case PendingRequest::Completion: {
        QJsonArray arr;
        if (result.isArray())
            arr = result.toArray();
        else if (result.isObject())
            arr = result.toObject().value(QStringLiteral("items")).toArray();

        QVector<LspCompletionItem> items;
        items.reserve(qMin(arr.size(), 60));
        for (const QJsonValue &v : arr) {
            const QJsonObject o = v.toObject();
            LspCompletionItem it;
            it.label = o.value(QStringLiteral("label")).toString();
            it.insertText = o.value(QStringLiteral("insertText")).toString();
            if (it.insertText.isEmpty() && o.contains(QStringLiteral("textEdit")))
                it.insertText = o.value(QStringLiteral("textEdit")).toObject().value(QStringLiteral("newText")).toString();
            it.detail = o.value(QStringLiteral("detail")).toString();
            it.kind = o.value(QStringLiteral("kind")).toInt();
            if (!it.label.isEmpty())
                items.push_back(it);
            if (items.size() >= 60)
                break;
        }
        emit completionReady(meta.absPath, meta.rev, meta.cursorPos, items);
        break;
    }

    case PendingRequest::Hover: {
        const QJsonObject o = result.toObject();
        const QJsonValue contents = o.value(QStringLiteral("contents"));
        QString text;
        if (contents.isString()) {
            text = contents.toString();
        } else if (contents.isObject()) {
            text = contents.toObject().value(QStringLiteral("value")).toString();
        } else if (contents.isArray()) {
            QStringList parts;
            for (const QJsonValue &v : contents.toArray()) {
                if (v.isString())
                    parts << v.toString();
                else if (v.isObject())
                    parts << v.toObject().value(QStringLiteral("value")).toString();
            }
            text = parts.join('\n');
        }
        if (!text.trimmed().isEmpty())
            emit hoverReady(meta.absPath, meta.rev, text.trimmed(), meta.globalPos);
        break;
    }

    case PendingRequest::Definition: {
        QJsonObject loc;
        if (result.isArray() && !result.toArray().isEmpty())
            loc = result.toArray().first().toObject();
        else if (result.isObject())
            loc = result.toObject();
        const QString uri = loc.contains(QStringLiteral("targetUri"))
                                ? loc.value(QStringLiteral("targetUri")).toString()
                                : loc.value(QStringLiteral("uri")).toString();
        const QJsonObject range = loc.contains(QStringLiteral("targetSelectionRange"))
                                      ? loc.value(QStringLiteral("targetSelectionRange")).toObject()
                                      : loc.value(QStringLiteral("range")).toObject();
        const QJsonObject start = range.value(QStringLiteral("start")).toObject();
        const QString absTarget = uriToFilePath(uri);
        const int line0 = start.value(QStringLiteral("line")).toInt(-1);
        const int ch = start.value(QStringLiteral("character")).toInt(0);
        if (!absTarget.isEmpty() && line0 >= 0) {
            int byteCol = ch;
            const QByteArray cached = m_docCache.value(absTarget);
            if (!cached.isEmpty()) {
                const QList<QByteArray> lines = cached.split('\n');
                if (line0 < lines.size())
                    byteCol = LspPositionCodec::lspCharToUtf8Byte(lines.at(line0), ch, m_encoding);
            }
            emit definitionReady(absTarget, line0 + 1, byteCol);
        }
        break;
    }

    case PendingRequest::Shutdown:
        break;
    }
}

void LspClient::handleNotification(const QString &method, const QJsonObject &params)
{
    if (method != QLatin1String("textDocument/publishDiagnostics"))
        return;
    const QString absPath = uriToFilePath(params.value(QStringLiteral("uri")).toString());
    if (absPath.isEmpty())
        return;

    const QList<QByteArray> lines = m_docCache.value(absPath).split('\n');
    QVector<EditorDiagnostic> diags;
    for (const QJsonValue &v : params.value(QStringLiteral("diagnostics")).toArray()) {
        const QJsonObject o = v.toObject();
        const QJsonObject range = o.value(QStringLiteral("range")).toObject();
        const QJsonObject start = range.value(QStringLiteral("start")).toObject();
        const QJsonObject end = range.value(QStringLiteral("end")).toObject();
        const int line0 = start.value(QStringLiteral("line")).toInt(0);
        const int sc = start.value(QStringLiteral("character")).toInt(0);
        const int ec = (end.value(QStringLiteral("line")).toInt(line0) == line0)
                           ? end.value(QStringLiteral("character")).toInt(sc)
                           : sc + 1;
        EditorDiagnostic d;
        d.line = line0 + 1;
        if (line0 >= 0 && line0 < lines.size()) {
            d.colStart = LspPositionCodec::lspCharToUtf8Byte(lines.at(line0), sc, m_encoding);
            d.colEnd = LspPositionCodec::lspCharToUtf8Byte(lines.at(line0), ec, m_encoding);
        }
        d.isWarning = o.value(QStringLiteral("severity")).toInt(1) != 1;
        d.message = o.value(QStringLiteral("message")).toString();
        diags.push_back(d);
    }
    emit diagnosticsReady(absPath, diags);
}

void LspClient::cacheDocument(const QString &absPath, const QByteArray &utf8Text)
{
    static constexpr qint64 kMaxFileBytes = 2 * 1024 * 1024;
    static constexpr qint64 kMaxTotalBytes = 8 * 1024 * 1024;

    uncacheDocument(absPath);
    if (utf8Text.size() > kMaxFileBytes)
        return;

    while (!m_docCacheOrder.isEmpty() && m_docCacheBytes + utf8Text.size() > kMaxTotalBytes) {
        const QString oldest = m_docCacheOrder.takeFirst();
        const auto it = m_docCache.find(oldest);
        if (it != m_docCache.end()) {
            m_docCacheBytes -= it.value().size();
            m_docCache.erase(it);
        }
    }
    m_docCache.insert(absPath, utf8Text);
    m_docCacheOrder.append(absPath);
    m_docCacheBytes += utf8Text.size();
}

void LspClient::uncacheDocument(const QString &absPath)
{
    const auto it = m_docCache.find(absPath);
    if (it != m_docCache.end()) {
        m_docCacheBytes -= it.value().size();
        m_docCache.erase(it);
        m_docCacheOrder.removeAll(absPath);
    }
}

void LspClient::clearDocumentCache()
{
    m_docCache.clear();
    m_docCacheOrder.clear();
    m_docCacheBytes = 0;
}

void LspClient::didOpen(const QString &absPath, const QString &lspLangId, quint64 rev, const QByteArray &utf8Text)
{
    cacheDocument(absPath, utf8Text);
    if (!m_initialized) {
        m_queuedOpens.push_back({absPath, lspLangId, rev, utf8Text});
        return;
    }
    sendNotification(
        QStringLiteral("textDocument/didOpen"),
        QJsonObject{{QStringLiteral("textDocument"),
                     QJsonObject{{QStringLiteral("uri"), filePathToUri(absPath)},
                                 {QStringLiteral("languageId"), lspLangId},
                                 {QStringLiteral("version"), qint64(rev)},
                                 {QStringLiteral("text"), QString::fromUtf8(utf8Text)}}}});
}

void LspClient::didChange(const QString &absPath, quint64 rev, const QByteArray &utf8Text)
{
    cacheDocument(absPath, utf8Text);
    if (!m_initialized)
        return;
    sendNotification(
        QStringLiteral("textDocument/didChange"),
        QJsonObject{
            {QStringLiteral("textDocument"),
             QJsonObject{{QStringLiteral("uri"), filePathToUri(absPath)}, {QStringLiteral("version"), qint64(rev)}}},
            {QStringLiteral("contentChanges"),
             QJsonArray{QJsonObject{{QStringLiteral("text"), QString::fromUtf8(utf8Text)}}}},
        });
}

void LspClient::didSave(const QString &absPath)
{
    if (!m_initialized)
        return;
    sendNotification(QStringLiteral("textDocument/didSave"),
                     QJsonObject{{QStringLiteral("textDocument"),
                                  QJsonObject{{QStringLiteral("uri"), filePathToUri(absPath)}}}});
}

void LspClient::didClose(const QString &absPath)
{
    uncacheDocument(absPath);
    if (!m_initialized)
        return;
    sendNotification(QStringLiteral("textDocument/didClose"),
                     QJsonObject{{QStringLiteral("textDocument"),
                                  QJsonObject{{QStringLiteral("uri"), filePathToUri(absPath)}}}});
}

void LspClient::requestCompletion(const QString &absPath, quint64 rev, int cursorPos, int line0, int byteCol,
                                  const QByteArray &utf8Line)
{
    if (!m_initialized)
        return;
    const int lspCol = LspPositionCodec::utf8ByteToLspChar(utf8Line, byteCol, m_encoding);
    PendingRequest meta;
    meta.kind = PendingRequest::Completion;
    meta.absPath = absPath;
    meta.rev = rev;
    meta.cursorPos = cursorPos;
    sendRequest(QStringLiteral("textDocument/completion"),
                QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), filePathToUri(absPath)}}},
                            {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), line0},
                                                                     {QStringLiteral("character"), lspCol}}}},
                meta);
}

void LspClient::requestHover(const QString &absPath, quint64 rev, int line0, int byteCol, const QByteArray &utf8Line,
                             const QPoint &globalPos)
{
    if (!m_initialized)
        return;
    const int lspCol = LspPositionCodec::utf8ByteToLspChar(utf8Line, byteCol, m_encoding);
    PendingRequest meta;
    meta.kind = PendingRequest::Hover;
    meta.absPath = absPath;
    meta.rev = rev;
    meta.globalPos = globalPos;
    sendRequest(QStringLiteral("textDocument/hover"),
                QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), filePathToUri(absPath)}}},
                            {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), line0},
                                                                     {QStringLiteral("character"), lspCol}}}},
                meta);
}

void LspClient::requestDefinition(const QString &absPath, quint64 rev, int line0, int byteCol, const QByteArray &utf8Line)
{
    if (!m_initialized)
        return;
    const int lspCol = LspPositionCodec::utf8ByteToLspChar(utf8Line, byteCol, m_encoding);
    PendingRequest meta;
    meta.kind = PendingRequest::Definition;
    meta.absPath = absPath;
    meta.rev = rev;
    sendRequest(QStringLiteral("textDocument/definition"),
                QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), filePathToUri(absPath)}}},
                            {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), line0},
                                                                     {QStringLiteral("character"), lspCol}}}},
                meta);
}

// ------------------------------------------------------------------ LspManager

LspManager::LspManager(QObject *parent) : QObject(parent) {}

LspManager::~LspManager()
{
    shutdownAll();
}

static QString serverKey(const QString &langId, const QString &rootDir)
{
    const QString normLang = (langId == QLatin1String("cpp")) ? QStringLiteral("c") : langId;
    return normLang + '|' + QDir(rootDir).absolutePath();
}

LspClient *LspManager::existingClientFor(const QString &langId, const QString &rootDir) const
{
    return m_clients.value(serverKey(langId, rootDir), nullptr);
}

LspClient *LspManager::clientFor(const QString &langId, const QString &rootDir)
{
    if (langId.isEmpty() || rootDir.isEmpty())
        return nullptr;
    const QString key = serverKey(langId, rootDir);
    if (LspClient *c = m_clients.value(key, nullptr)) {
        if (c->isRunning()) {
            touchKey(key);
            return c;
        }
        m_clients.remove(key);
        c->deleteLater();
    }

    const LanguageProfile *prof = LanguageRegistry::instance().findById(langId);
    if (!prof || prof->languageServer.program.isEmpty())
        return nullptr;

    const ToolStatus st = LanguageRegistry::instance().checkToolStatus(langId);
    if (!st.lspAvailable || st.lspExecutable.isEmpty())
        return nullptr;

    return startCustomClient(langId, rootDir, st.lspExecutable, prof->languageServer.args);
}

LspClient *LspManager::startCustomClient(const QString &langId, const QString &rootDir,
                                         const QString &program, const QStringList &args)
{
    const QString key = serverKey(langId, rootDir);
    if (LspClient *old = m_clients.take(key)) {
        old->shutdown();
        old->deleteLater();
    }

    auto *client = new LspClient(langId, rootDir, this);
    if (!client->start(program, args)) {
        delete client;
        return nullptr;
    }
    wireClient(key, client);
    touchKey(key);
    enforceServerCap();
    return client;
}

void LspManager::wireClient(const QString &key, LspClient *client)
{
    m_clients.insert(key, client);
    connect(client, &LspClient::diagnosticsReady, this, &LspManager::diagnosticsReady);
    connect(client, &LspClient::completionReady, this, &LspManager::completionReady);
    connect(client, &LspClient::hoverReady, this, &LspManager::hoverReady);
    connect(client, &LspClient::definitionReady, this, &LspManager::definitionReady);
    connect(client, &LspClient::protocolError, this,
            [this, lang = client->languageId()](const QString &reason) { emit protocolError(lang, reason); });
    connect(client, &LspClient::serverExited, this, [this, key, client](int) {
        if (m_clients.value(key) == client) {
            m_clients.remove(key);
            m_mruKeys.removeAll(key);
            if (QTimer *t = m_idleTimers.take(key))
                t->deleteLater();
            client->deleteLater();
        }
    });
}

void LspManager::touchKey(const QString &key)
{
    m_mruKeys.removeAll(key);
    m_mruKeys.prepend(key);

    // Il server attivo non scade; il precedente scade dopo m_idleTimeoutMs
    if (QTimer *activeTimer = m_idleTimers.value(key))
        activeTimer->stop();
    if (m_mruKeys.size() >= 2) {
        const QString prevKey = m_mruKeys.at(1);
        QTimer *t = m_idleTimers.value(prevKey);
        if (!t) {
            t = new QTimer(this);
            t->setSingleShot(true);
            connect(t, &QTimer::timeout, this, [this, prevKey] {
                if (m_mruKeys.indexOf(prevKey) > 0) {
                    if (LspClient *c = m_clients.take(prevKey)) {
                        c->shutdown();
                        c->deleteLater();
                    }
                    m_mruKeys.removeAll(prevKey);
                    if (QTimer *tm = m_idleTimers.take(prevKey))
                        tm->deleteLater();
                }
            });
            m_idleTimers.insert(prevKey, t);
        }
        t->start(m_idleTimeoutMs);
    }
}

void LspManager::enforceServerCap()
{
    // Conserva quello attivo e al massimo il precedente (spec §7).
    while (m_mruKeys.size() > 2) {
        const QString oldest = m_mruKeys.takeLast();
        if (LspClient *c = m_clients.take(oldest)) {
            c->shutdown();
            c->deleteLater();
        }
        if (QTimer *t = m_idleTimers.take(oldest))
            t->deleteLater();
    }
}

void LspManager::shutdownAll()
{
    for (QTimer *t : m_idleTimers)
        t->deleteLater();
    m_idleTimers.clear();
    for (LspClient *c : m_clients) {
        c->shutdown();
        c->deleteLater();
    }
    m_clients.clear();
    m_mruKeys.clear();
}
