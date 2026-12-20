#pragma once

#include "LanguageDetector.h"
#include "SessionManager.h"

#include <QByteArray>
#include <QDateTime>
#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <QVector>

#include <optional>

class LatexEditor;
class QWidget;

using DocumentId = quint64; // > 0, monotono nel processo
using ProjectId = quint64;  // 0 = Scratch / file esterno; > 0 = progetto aperto

enum class TextEncoding { Utf8, Utf16LE, Utf16BE, Windows1252, Latin1 };
enum class EolStyle { LF, CRLF, CR, Mixed };
enum class LoadState { Unloaded, Loading, Ready, LoadFailed };

struct DiskVersion {
    quint64 dev = 0;
    quint64 ino = 0;
    qint64 size = -1;
    qint64 mtimeNs = 0;
    QByteArray sha256;
    QByteArray rawBytes;

    bool valid() const { return size >= 0 && !sha256.isEmpty(); }
    bool sameContentAndStat(const DiskVersion &o) const
    {
        return valid() && o.valid() && size == o.size && mtimeNs == o.mtimeNs && sha256 == o.sha256;
    }

    static bool readFromFile(const QString &absPath, DiskVersion &out, QString *errorOut = nullptr);
};

struct DecodedText {
    QString text;
    TextEncoding encoding = TextEncoding::Utf8;
    bool hasBom = false;
    EolStyle eol = EolStyle::LF;
    bool lossy = false;
};

struct DocumentRecord {
    DocumentId id = 0;
    ProjectId ownerProjectId = 0;
    QString canonicalPath;    // vuoto se foglio senza nome
    QString draftId;
    QString originInstanceId;
    QString languageId;
    QPointer<LatexEditor> editor;
    LoadState loadState = LoadState::Unloaded;
    quint64 loadGen = 0;
    quint64 editRev = 0;
    TextEncoding encoding = TextEncoding::Utf8;
    bool hasBom = false;
    EolStyle eol = EolStyle::LF;
    bool decodeLossy = false;
    DiskVersion diskVersion;
    bool externalConflict = false;
    bool isPreview = false;
    bool hasRecoveredDraft = false;
    QByteArray draftBaseDiskSha256;
    quint64 draftGen = 0;
    qint64 firstDirtyMs = 0;
    bool userChoseLanguage = false;
    bool proposalDismissed = false;
    QString proposedLanguageId;
    QString runTarget;
    int savedPdfPage = 0;
    double savedPdfZoom = 1.0;
    bool savedPdfFitWidth = true;
};

// Proprietario unico dello stato dei documenti (docs/ARCHITETTURA.md §2–§3):
// - identità stabile DocumentId e lookup da QWidget* (mai indice visivo in lista parallela);
// - lettura asincrona con stati espliciti Loading/Ready/LoadFailed e precedenza alle bozze;
// - codec rigoroso UTF-8/UTF-16/Windows-1252/Latin-1, BOM e EOL preservati al salvataggio;
// - salvataggio sicuro con conferma su percorso finale e verifica DiskVersion esatta (SHA-256 + stat).
class DocumentController : public QObject {
    Q_OBJECT
public:
    explicit DocumentController(QString instanceId, QObject *parent = nullptr);
    ~DocumentController() override;

    // Helper statici testabili per codec e fine riga.
    static DecodedText decodeBytes(const QByteArray &raw,
                                   std::optional<TextEncoding> forcedEncoding = std::nullopt);
    static QByteArray encodeText(const QString &text,
                                 TextEncoding encoding,
                                 bool hasBom,
                                 EolStyle eol,
                                 bool *lossyOut = nullptr);
    static QString encodingLabel(TextEncoding enc, bool hasBom);
    static QString eolLabel(EolStyle eol);
    static QString appendDefaultExtensionIfMissing(const QString &path, const QString &languageId);

    // Creazione / apertura / recupero.
    DocumentId newUntitled(ProjectId owner, const QString &langId, bool insertTemplate);
    DocumentId openFile(ProjectId owner,
                        const QString &path,
                        const QString &projectDirForDetect,
                        bool preview,
                        const QVector<RecoveredDraft> &matchingDrafts = {},
                        int targetLine = 0,
                        int targetCol = 0);
    DocumentId openStandaloneDraft(ProjectId owner, const RecoveredDraft &draft, bool conflictCopy = false);

    // Applica una bozza recuperata a un documento già creato (anche se ancora in stato Loading).
    bool applyRecoveredDraft(DocumentId id, const RecoveredDraft &draft);

    DocumentRecord *record(DocumentId id);
    const DocumentRecord *record(DocumentId id) const;
    DocumentId idForWidget(const QWidget *w) const;
    DocumentId findByCanonicalPath(const QString &path) const;
    DocumentId findPreviewDocument() const;
    QVector<DocumentId> allDocumentIds() const;
    QVector<DocumentId> documentsForProject(ProjectId projectId) const;

    struct SaveResult {
        bool ok = false;
        bool needsOverwriteConfirm = false;
        bool needsConflictPrompt = false;
        bool needsEncodingChoice = false;
        QString finalTargetPath;
        DiskVersion latestDisk;
        QString error;
    };

    // Salva il documento verificando stato Ready, codifica non lossy, percorso finale e DiskVersion esatta.
    SaveResult save(DocumentId id,
                    const QString &explicitTargetPath = {},
                    std::optional<DiskVersion> confirmedDiskOverwrite = std::nullopt,
                    bool allowOverwriteNewPath = false);

    bool reloadFromDisk(DocumentId id);
    bool reopenWithEncoding(DocumentId id, TextEncoding enc);
    void onPathRenamed(const QString &oldPath, const QString &newPath);
    void onPathDeleted(const QString &absPath);
    void closeDocument(DocumentId id, bool discardDraft);

    void watchFile(const QString &absPath);
    void unwatchFile(const QString &absPath);

signals:
    void documentCreated(DocumentId id, LatexEditor *editor);
    void documentReady(DocumentId id, int targetLine, int targetCol);
    void documentLoadFailed(DocumentId id, const QString &error);
    void documentDecodeIssue(DocumentId id, const QString &detail);
    void documentConflict(DocumentId id, const DiskVersion &diskVersion);
    void documentSaved(DocumentId id, const QString &canonicalPath);
    void documentRenamed(DocumentId id, const QString &oldPath, const QString &newPath);
    void documentClosed(DocumentId id, const QString &oldPath, ProjectId ownerProjectId);

private slots:
    void onDiskFileChanged(const QString &path);

private:
    QString canonicalizePath(const QString &path) const;

    QString m_instanceId;
    DocumentId m_nextId = 1;
    QHash<DocumentId, DocumentRecord *> m_records;
    QHash<const QWidget *, DocumentId> m_widgetToId;
    QVector<DocumentId> m_order;
    QFileSystemWatcher m_watcher;
    QThreadPool m_ioPool;
};
