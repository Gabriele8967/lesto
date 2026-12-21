#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

struct TabSessionState {
    QString filePath;    // vuoto se foglio senza nome
    QString draftId;     // identificatore per il recupero bozze
    QString languageId;
    int cursorLine = 0;
    int cursorCol = 0;
    bool isPreview = false;
    int pdfPage = 0;
    double pdfZoom = 1.0;
    bool pdfFitWidth = true;
};

struct ProjectSessionState {
    QString projectDir;
    QVector<TabSessionState> tabs;
    int activeTabIndex = 0;
    QString activeTabPath;
    QString activeTabDraftId;
    QStringList expandedFolders;
    bool sidebarVisible = true;
    int viewMode = 0; // MainWindow::ViewMode
    int pdfPage = 0;
    double pdfZoom = 1.0;
    bool pdfFitWidth = true;
    QString runTarget;
    QString latexMainFile;
};

struct RecoveredDraft {
    QString instanceId;       // istanza proprietaria corrente (isolamento multi-istanza)
    QString draftId;          // identificatore locale in questa istanza (fresco a ogni adozione, #10)
    QString originInstanceId; // istanza di origine prima dell'adozione (#10)
    QString originDraftId;    // draftId di origine prima dell'adozione (#10)
    QString projectDir;       // progetto proprietario della bozza (o vuoto se globale)
    QString filePath;         // vuoto se foglio senza nome
    QString languageId;
    QByteArray content;
    QByteArray contentSha256;
    quint64 generation = 0;
    int cursorLine = 0;
    int cursorCol = 0;

    // Formato del documento (#8, N2): persistiti con la bozza per non alterare codifica/BOM/EOL al recupero
    bool hasFormatMeta = false;
    QString encodingName; // "utf8", "utf16le", "utf16be", "windows-1252", "latin1"
    bool hasBom = false;
    QString eolName; // "lf", "crlf", "cr", "mixed"

    // Versione di base su disco al momento dell'apertura/salvataggio (N1 / c1.sh):
    // consente di rilevare modifiche esterne avvenute mentre Lesto era chiuso/crashato!
    bool hasBaseDiskVersion = false;
    QByteArray baseDiskSha256;
    qint64 baseDiskSize = -1;
    qint64 baseDiskMtimeNs = 0;
};

// Gestisce progetti recenti (ultimi 3), ripristino sessione (schede, cursori,
// cartelle espanse) e recupero locale delle bozze dopo arresto anomalo (spec §2, §4).
// I dati vengono salvati in XDG_STATE_HOME / XDG_DATA_HOME (non nella cache),
// con migrazione automatica da eventuali file legacy in XDG_CACHE_HOME e isolamento multi-istanza.
class SessionManager {
public:
    static QString stateBaseDir();
    static QString sessionsDir();
    static QString recoveryDir();
    static QString instancesDir();

    // Migra eventuali sessioni/bozze legacy da XDG_CACHE_HOME senza sovrascrivere file più recenti.
    static void migrateFromLegacyCacheIfNeeded();

    static QStringList recentProjects();
    static void addRecentProject(const QString &dirPath);

    // Sessione per progetto e finestra (<projKey>.<windowId>.json + puntatore latest, #25).
    static void saveProjectSession(const ProjectSessionState &state, const QString &windowId = {});
    static ProjectSessionState loadProjectSession(const QString &projectDir, const QString &currentWindowId = {});
    static QString sessionFilePath(const QString &projectDir, const QString &windowId = {});

    static QString lastProjectDir();
    static void setLastProjectDir(const QString &dirPath);

    // Gestione istanze (supporto sicuro a due o più istanze aperte contemporaneamente).
    static QString createInstanceId();
    static void registerInstance(const QString &instanceId);
    static void unregisterInstance(const QString &instanceId);
    static bool isInstanceAlive(const QString &instanceId);

    // Recupero bozze: ogni istanza salva nella propria sottocartella recovery/<instanceId>/.
    // Scrittura generazionale verificata (contenuto + sha256 + metadati): restituisce true solo se verificata.
    static bool saveDraft(const RecoveredDraft &draft, quint64 *savedGenOut = nullptr);
    static void removeDraft(const QString &instanceId, const QString &draftId);
    // Rimuove solo le bozze dell'istanza specificata (mai quelle non ancora recuperate di altre istanze).
    static void clearInstanceDrafts(const QString &instanceId);

    // Carica le bozze di istanze morte (o legacy) compatibili con projectDir (se vuoto: tutte).
    static QVector<RecoveredDraft> loadRecoverableDrafts(const QString &currentInstanceId,
                                                         const QString &projectDir = {},
                                                         const QString &filePathFilter = {});

    // Adotta una bozza recuperata sotto la nuova istanza in modo atomico:
    // assegna un NUOVO draftId locale preservando originInstanceId/originDraftId (#10),
    // scrive e verifica la nuova copia PRIMA di rimuovere l'originale; se fallisce lascia intatto l'originale (#9).
    static bool adoptDraft(const RecoveredDraft &oldDraft,
                           const QString &newInstanceId,
                           QString *newLocalDraftIdOut = nullptr);

    // Mappa di ripiego legata a (istanza, bozza, generazione) se saveDraft fallisce durante una rinomina (#13).
    static bool recordRenameFallback(const QString &instanceId,
                                     const QString &draftId,
                                     quint64 generation,
                                     const QString &oldPath,
                                     const QString &newPath);
    static QString resolveRenameFallback(const QString &instanceId,
                                         const QString &draftId,
                                         quint64 generation,
                                         const QString &path);
    static void retireRenameFallback(const QString &instanceId, const QString &draftId, quint64 generation);

    // Helper di compatibilità per i test esistenti
    static void removeDraft(const QString &draftId);
    static QVector<RecoveredDraft> loadAllDrafts();
    static void clearAllDrafts();
};
