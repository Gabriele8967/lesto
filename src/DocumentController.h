#pragma once

#include "LanguageDetector.h"
#include "SessionManager.h"

#include <QByteArray>
#include <QDateTime>
#include <QFileSystemWatcher>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <QVector>

#include <memory>
#include <optional>

class LatexEditor;
class QWidget;

using DocumentId = quint64; // > 0, monotono nel processo
using ProjectId = quint64;  // 0 = Scratch / file esterno; > 0 = progetto aperto

enum class TextEncoding { Utf8, Utf16LE, Utf16BE, Windows1252, Latin1 };
enum class EolStyle { LF, CRLF, CR, Mixed };
enum class LoadState { Unloaded, Loading, Ready, LoadFailed };
enum class DocumentKind { Text, Pdf, Image, Binary };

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
    // Restituisce solo i metadati (senza trattenere in RAM i byte grezzi di file grandi).
    DiskVersion metadataOnly() const
    {
        DiskVersion m;
        m.dev = dev;
        m.ino = ino;
        m.size = size;
        m.mtimeNs = mtimeNs;
        m.sha256 = sha256;
        return m;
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

// Unico record di stato per ogni documento aperto (nessuno stato duplicato in MainWindow).
struct DocumentRecord {
    DocumentId id = 0;
    ProjectId ownerProjectId = 0;
    QString ownerProjectDir;  // radice canonica del progetto proprietario (vuota se scratch/esterno)
    DocumentKind kind = DocumentKind::Text;
    bool isBuiltinSample = false;
    bool explicitFileTrusted = false;
    bool forceReadOnly = false; // true per file binari aperti esplicitamente in sola lettura

    QString filePath;         // percorso canonico assoluto (vuoto se foglio senza nome o copia di recupero)
    QString draftId;          // ID bozza locale nell'istanza corrente
    QString sourceInstanceId; // istanza direttamente letta al recupero (#10: deduplica su coppia diretta!)
    QString sourceDraftId;    // draftId direttamente letto al recupero (#10)
    QString originInstanceId; // istanza di origine (provenienza, #10)
    QString originDraftId;    // draftId di origine (provenienza, #10)
    QString conflictRecoveryTitle; // es. "prova.py (recupero)" se copia distinta (#10)

    QString languageId;
    QPointer<LatexEditor> editor;
    QPointer<QWidget> customWidget; // PdfDocumentTab* per PDF, ImageDocumentTab* per immagini, BinaryFilePlaceholder* per binari

    QWidget *tabWidget() const;

    LoadState loadState = LoadState::Unloaded;
    quint64 loadGen = 0;
    QString loadError;

    // Formato del testo (#8, N2)
    TextEncoding encoding = TextEncoding::Utf8;
    bool hasBom = false;
    EolStyle eol = EolStyle::LF;
    bool hasFormatMeta = true;
    bool decodeLossy = false;

    // Versione corrente su disco e versione di base da cui deriva il buffer (N1 / c1.sh, #11)
    DiskVersion diskVersion;
    bool hasBaseDiskVersion = false;
    DiskVersion baseDiskVersion;
    bool needsBaseVerification = false;
    bool externalConflict = false;

    bool isPreview = false;
    bool hasRecoveredDraft = false;

    // Stato persistenza autosalvataggio bozza (N7)
    bool draftPersistFailed = false;
    QString lastDraftError;
    quint64 lastDraftSavedRev = ~0ULL;
    QString lastDraftSavedPath;
    QString lastDraftSavedLang;
    quint64 draftEpoch = 0;
    quint64 lastPersistedDraftGen = 0;

    bool userChoseLanguage = false;
    bool proposalDismissed = false;
    QString proposedLanguageId;
    QString runTarget;
    int savedPdfPage = 0;
    double savedPdfZoom = 1.0;
    bool savedPdfFitWidth = true;
};

// Proprietario UNICO dello stato dei documenti (docs/ARCHITETTURA.md §2–§3, Incarico A):
// - apertura asincrona con stati espliciti Loading/Ready/LoadFailed e riavvio su rename durante Loading (N9);
// - codec rigoroso UTF-8/UTF-16/Windows-1252/Latin-1, BOM e EOL persistiti anche nelle bozze (#8, N2);
// - versione di base persistita nelle bozze e confrontata al primo salvataggio (N1 / c1.sh);
// - nessuna riapertura di codifica scarta modifiche/bozze senza conferma esplicita (N2 / c2.sh);
// - salvataggio sicuro con conferma su estensione aggiunta (#2), errore se rilettura fallisce (#11)
//   e verifica DiskVersion esatta (SHA-256 + stat);
// - autosalvataggio bozze con debounce 800 ms, max-wait 5 s (#12), stato fallimento + retry 5 s (N7)
//   e adozione atomica con nuovo draftId locale (#9, #10).
class DocumentController : public QObject {
    Q_OBJECT
public:
    explicit DocumentController(QString instanceId, QObject *parent = nullptr);
    ~DocumentController() override;

    QString instanceId() const { return m_instanceId; }

    // Helper statici testabili per codec, nomi formato e fine riga.
    static DecodedText decodeBytes(const QByteArray &raw,
                                   std::optional<TextEncoding> forcedEncoding = std::nullopt);
    static QByteArray encodeText(const QString &text,
                                 TextEncoding encoding,
                                 bool hasBom,
                                 EolStyle eol,
                                 bool *lossyOut = nullptr);
    static QString encodingLabel(TextEncoding enc, bool hasBom);
    static QString eolLabel(EolStyle eol);
    static QString encodingToName(TextEncoding enc);
    static std::optional<TextEncoding> encodingFromName(const QString &name);
    static QString eolToName(EolStyle eol);
    static std::optional<EolStyle> eolFromName(const QString &name);
    static QString appendDefaultExtensionIfMissing(const QString &path, const QString &languageId);
    // Riconosce PDF (estensione .pdf oppure magic "%PDF-" a offset 0 su file senza estensione testuale nota)
    // e altri file binari leggendo i primi 8 KB (poi confermati sull'intero contenuto nel worker).
    static DocumentKind detectFileKind(const QString &absPath,
                                       qint64 *sizeOut = nullptr,
                                       bool *detectedPdfByContentOut = nullptr);
    static bool hasBinaryContent(const QByteArray &rawBytes);
    static bool isKnownTextFileName(const QString &absPath);

    // Converte una scheda binaria in vista testo in sola lettura (mai salvabile, nessuna bozza).
    bool openBinaryAsReadOnlyText(DocumentId id);

    // Creazione / apertura / recupero.
    DocumentId newUntitled(ProjectId ownerProjectId,
                           const QString &ownerProjectDir,
                           const QString &langId,
                           bool insertTemplate = false);

    // Se reuseDocId != 0 (es. foglio vuoto iniziale o scheda anteprima), riutilizza quel record/editor.
    DocumentId openFile(ProjectId ownerProjectId,
                        const QString &ownerProjectDir,
                        const QString &path,
                        const QString &projectDirForDetect,
                        bool preview = false,
                        int targetLine = 0,
                        int targetCol = 0,
                        DocumentId reuseDocId = 0);

    // Recupera bozze da istanze terminate/legacy: adotta con nuovo draftId locale (#10),
    // ripristina codifica/BOM/EOL (#8, N2) e versione di base su disco (N1).
    int recoverDrafts(const QString &projectFilter,
                      const QString &fileFilter,
                      ProjectId currentProjectId,
                      const QString &currentProjectDir,
                      DocumentId reusableEmptyDocId = 0);

    DocumentRecord *record(DocumentId id);
    const DocumentRecord *record(DocumentId id) const;
    DocumentId idForWidget(const QWidget *w) const;
    DocumentId findByCanonicalPath(const QString &path) const;
    DocumentId findPreviewDocument() const;
    QVector<DocumentId> allDocumentIds() const;
    QVector<DocumentId> documentsForProject(ProjectId projectId) const;
    QString canonicalizePath(const QString &path) const;

    void promotePreview(DocumentId id);
    void setLanguage(DocumentId id, const QString &langId, bool userChosen = true);
    void setDraftAutosaveIntervalsForTest(int debounceMs, int maxWaitMs, int retryMs);
    void setDraftWorkerDelayForTest(int ms) { m_draftWorkerDelayMs = ms; }
    void setAfterSaveCommitHookForTest(std::function<void(const QString &)> hook)
    {
        m_afterSaveCommitHookForTest = std::move(hook);
    }

    struct SaveResult {
        bool ok = false;
        bool needsOverwriteConfirm = false;
        bool needsConflictPrompt = false;
        bool needsEncodingChoice = false;
        bool needsSaveAs = false; // #11: file esistente non verificabile in lettura -> offrire Salva con nome
        QString finalTargetPath;
        DiskVersion latestDisk;
        QString error;
    };

    // Unico punto di salvataggio su disco: controlla Ready, !decodeLossy, percorso finale,
    // rilettura verificabile (#11), baseDiskVersion (N1) e DiskVersion confermata (#11).
    SaveResult save(DocumentId id,
                    const QString &explicitTargetPath = {},
                    std::optional<DiskVersion> confirmedDiskOverwrite = std::nullopt,
                    bool allowOverwriteNewPath = false);

    bool reloadFromDisk(DocumentId id);
    // N2 (c2.sh): NON scarta mai modifiche/bozze se discardUnsavedConfirmed == false!
    bool reopenWithEncoding(DocumentId id, TextEncoding enc, bool discardUnsavedConfirmed = false);
    // Cambia la codifica del buffer in memoria senza ricaricare/scartare il testo.
    bool setBufferEncoding(DocumentId id, TextEncoding enc, bool hasBom = false);

    // Rinomina / eliminazione dal filesystem: aggiorna watcher, metadati bozza (#13) e riavvia Loading (N9).
    bool onPathRenamed(const QString &oldPath, const QString &newPath);
    void onPathDeleted(const QString &absPath);

    // Chiusura documento (rimuove bozza locale se discardDraft, distrugge editor e record).
    void closeDocument(DocumentId id, bool discardDraft = true);
    void closeCleanDocumentsOfOtherProjects(ProjectId keepProjectId);

    // Autosalvataggio bozze (debounce 800 ms + max-wait 5 s + retry 5 s su errore N7).
    void scheduleDraftAutosave();
    bool flushDrafts();
    bool persistDraftFor(DocumentId id);
    // Chiusura finestra confermata per tutte le schede: sincronizza il worker e rimuove le bozze scartate.
    void finalizeDraftsForExit(const QVector<DocumentId> &discardedIds);

    // Decodifica la versione su disco per il dialogo di confronto rispettando la codifica del documento.
    QString decodeDiskBytesForDiff(DocumentId id, const QByteArray &raw) const;

    void watchFile(const QString &absPath);
    void unwatchFile(const QString &absPath);

signals:
    void documentCreated(DocumentId id, LatexEditor *editor);
    void documentReused(DocumentId id);
    void documentWidgetReplaced(DocumentId id, QWidget *oldWidget, QWidget *newWidget);
    void documentClosing(DocumentId id, const QString &oldPath, const QString &langId, ProjectId ownerProjectId);
    void documentLoadCompleted(DocumentId id);
    void documentReady(DocumentId id, int targetLine, int targetCol);
    void documentLoadFailed(DocumentId id, const QString &error);
    void documentDecodeIssue(DocumentId id, const QString &detail);
    void documentConflict(DocumentId id, const DiskVersion &diskVersion);
    void documentSaved(DocumentId id, const QString &newCanonicalPath);
    void documentRenamed(DocumentId id, const QString &oldPath, const QString &newPath);
    void documentEdited(DocumentId id, quint64 rev);
    void documentTitleChanged(DocumentId id);
    void documentFormatChanged(DocumentId id);
    void draftPersistenceFailed(DocumentId id, const QString &error);
    void draftPersistenceRecovered(DocumentId id);

private:
    void wireEditor(DocumentRecord *rec);
    void convertTextTabToBinary(DocumentId id, qint64 fileSizeBytes);
    void startAsyncRead(DocumentId id, const QString &projectDirForDetect, int targetLine, int targetCol);
    void onDiskFileChanged(const QString &path);
    void checkDraftDiskConflict(DocumentRecord *r);
    void flushDraftsAsync();
    void waitPendingDraftSaves();
    void removeDraftSafe(DocumentRecord *r);
    bool needsDraftSave(const DocumentRecord *r, bool forceChangedCheck) const;
    bool buildDraftSnapshot(const DocumentRecord *r, RecoveredDraft &out) const;
    void applyDraftPersistOutcome(DocumentId id,
                                  quint64 epoch,
                                  quint64 rev,
                                  const QString &path,
                                  const QString &lang,
                                  bool ok,
                                  quint64 savedGen = 0);

    QString m_instanceId;
    DocumentId m_nextId = 1;
    QHash<DocumentId, DocumentRecord *> m_records;
    QHash<const QWidget *, DocumentId> m_widgetToId;
    QVector<DocumentId> m_order;
    QFileSystemWatcher m_watcher;
    QThreadPool m_ioPool;
    struct DraftCancelState {
        QMutex mu;
        QSet<QString> cancelledDraftIds;
        bool abortAll = false;
    };

    QThreadPool m_draftPool;
    bool m_draftJobActive = false;
    bool m_draftReschedulePending = false;
    QSet<DocumentId> m_inFlightDraftIds;
    QSet<QString> m_deferredDraftRemovals;
    std::shared_ptr<DraftCancelState> m_draftCancelState;

    QTimer m_draftTimer;
    QTimer m_draftMaxWaitTimer;
    QTimer m_draftRetryTimer;
    bool m_suppressEditSignals = false;
    int m_draftWorkerDelayMs = 0;
    std::function<void(const QString &)> m_afterSaveCommitHookForTest;
};
