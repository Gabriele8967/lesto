#pragma once

#include "LatexEditor.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVector>

// Conversione esatta tra offset in byte UTF-8 (Scintilla) e posizioni negoziate LSP (UTF-16 o UTF-8).
// Testata con caratteri accentati ed emoji (spec §7).
namespace LspPositionCodec {
enum class Encoding { Utf16, Utf8 };

// Converte un byte offset nella riga UTF-8 in colonna LSP (UTF-16 code units oppure byte UTF-8).
int utf8ByteToLspChar(const QByteArray &utf8Line, int byteOffset, Encoding enc);
// Converte una colonna LSP in byte offset nella riga UTF-8.
int lspCharToUtf8Byte(const QByteArray &utf8Line, int lspChar, Encoding enc);
} // namespace LspPositionCodec

// Client JSON-RPC 2.0 asincrono per un singolo server LSP su stdio (spec §3, §6, §7).
class LspClient : public QObject {
    Q_OBJECT
public:
    explicit LspClient(QString langId, QString rootDir, QObject *parent = nullptr);
    ~LspClient() override;

    bool start(const QString &program, const QStringList &args);
    void shutdown();

    bool isRunning() const;
    bool isInitialized() const { return m_initialized; }
    QString languageId() const { return m_langId; }
    QString rootDir() const { return m_rootDir; }
    LspPositionCodec::Encoding positionEncoding() const { return m_encoding; }
    QByteArray recentStderr() const { return m_stderrBuf; }

    static QString filePathToUri(const QString &absPath);
    static QString uriToFilePath(const QString &uri);

    // Sincronizzazione documento
    void didOpen(const QString &absPath, const QString &lspLangId, quint64 rev, const QByteArray &utf8Text);
    void didChange(const QString &absPath, quint64 rev, const QByteArray &utf8Text);
    void didSave(const QString &absPath);
    void didClose(const QString &absPath);

    // Richieste numerate legate a documento, revisione e posizione
    void requestCompletion(const QString &absPath, quint64 rev, int cursorPos, int line0, int byteCol, const QByteArray &utf8Line);
    void requestHover(const QString &absPath, quint64 rev, int line0, int byteCol, const QByteArray &utf8Line, const QPoint &globalPos);
    void requestDefinition(const QString &absPath, quint64 rev, int line0, int byteCol, const QByteArray &utf8Line);

signals:
    void initialized();
    void diagnosticsReady(const QString &absPath, const QVector<EditorDiagnostic> &diags);
    void completionReady(const QString &absPath, quint64 rev, int cursorPos, const QVector<LspCompletionItem> &items);
    void hoverReady(const QString &absPath, quint64 rev, const QString &text, const QPoint &globalPos);
    void definitionReady(const QString &targetAbsPath, int line1Based, int byteCol0Based);
    void serverExited(int exitCode);
    void protocolError(const QString &reason);

private:
    struct PendingRequest {
        enum Kind { Initialize, Completion, Hover, Definition, Shutdown };
        Kind kind = Initialize;
        QString absPath;
        quint64 rev = 0;
        int cursorPos = 0;
        QPoint globalPos;
    };

    int sendRequest(const QString &method, const QJsonObject &params, PendingRequest meta);
    void sendNotification(const QString &method, const QJsonObject &params);
    void writeMessage(const QJsonObject &obj);
    void onStdoutReady();
    void onStderrReady();
    void handleMessage(const QJsonObject &msg);
    void handleResponse(int id, const QJsonValue &result);
    void handleNotification(const QString &method, const QJsonObject &params);
    void sendTexLabNoAutoBuildConfig();
    void cacheDocument(const QString &absPath, const QByteArray &utf8Text);
    void uncacheDocument(const QString &absPath);
    void clearDocumentCache();

    QString m_langId;
    QString m_rootDir;
    QProcess *m_proc = nullptr;
    QByteArray m_readBuf;
    QByteArray m_stderrBuf;
    int m_nextId = 1;
    bool m_initialized = false;
    LspPositionCodec::Encoding m_encoding = LspPositionCodec::Encoding::Utf16;
    QHash<int, PendingRequest> m_pending;
    QHash<QString, QByteArray> m_docCache; // absPath -> ultimo testo UTF-8 (limitato a 8 MiB totali / 2 MiB per file)
    QStringList m_docCacheOrder;
    qint64 m_docCacheBytes = 0;
    struct QueuedOpen {
        QString absPath;
        QString lspLangId;
        quint64 rev = 0;
        QByteArray utf8Text;
    };
    QVector<QueuedOpen> m_queuedOpens;
};

// Gestisce l'avvio su richiesta dei server LSP, conservando il server attivo
// e al massimo il precedente per un breve intervallo (spec §7).
class LspManager : public QObject {
    Q_OBJECT
public:
    explicit LspManager(QObject *parent = nullptr);
    ~LspManager() override;

    void setIdleTimeoutMs(int ms) { m_idleTimeoutMs = ms; }

    // Restituisce (avviandolo se necessario) il client LSP per (langId, rootDir).
    // Restituisce nullptr se lo strumento non è installato o il linguaggio non ha LSP.
    LspClient *clientFor(const QString &langId, const QString &rootDir);
    LspClient *existingClientFor(const QString &langId, const QString &rootDir) const;

    // Avvia/registra un server esplicito (usato anche nei test con mock LSP).
    LspClient *startCustomClient(const QString &langId, const QString &rootDir,
                                 const QString &program, const QStringList &args);

    void shutdownAll();
    int activeServerCount() const { return m_clients.size(); }

signals:
    void diagnosticsReady(const QString &absPath, const QVector<EditorDiagnostic> &diags);
    void completionReady(const QString &absPath, quint64 rev, int cursorPos, const QVector<LspCompletionItem> &items);
    void hoverReady(const QString &absPath, quint64 rev, const QString &text, const QPoint &globalPos);
    void definitionReady(const QString &targetAbsPath, int line1Based, int byteCol0Based);
    void protocolError(const QString &langId, const QString &reason);

private:
    void wireClient(const QString &key, LspClient *client);
    void touchKey(const QString &key);
    void enforceServerCap();

    QHash<QString, LspClient *> m_clients;
    QStringList m_mruKeys; // [0] = attivo, [1] = precedente mantenuto brevemente
    QHash<QString, QTimer *> m_idleTimers;
    int m_idleTimeoutMs = 60000;
};
