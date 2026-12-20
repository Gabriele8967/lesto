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
};

struct ProjectSessionState {
    QString projectDir;
    QVector<TabSessionState> tabs;
    int activeTabIndex = 0;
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
    QString instanceId; // istanza proprietaria (per isolamento multi-istanza)
    QString draftId;
    QString projectDir; // progetto a cui appartiene la bozza (o vuoto se globale)
    QString filePath;   // vuoto se foglio senza nome
    QString languageId;
    QByteArray content;
    QByteArray contentSha256;
    quint64 generation = 0;
    int cursorLine = 0;
    int cursorCol = 0;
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

    static void saveProjectSession(const ProjectSessionState &state);
    static ProjectSessionState loadProjectSession(const QString &projectDir);

    static QString lastProjectDir();
    static void setLastProjectDir(const QString &dirPath);

    // Gestione istanze (supporto sicuro a due o più istanze aperte contemporaneamente).
    static QString createInstanceId();
    static void registerInstance(const QString &instanceId);
    static void unregisterInstance(const QString &instanceId);
    static bool isInstanceAlive(const QString &instanceId);

    // Recupero bozze: ogni istanza salva nella propria sottocartella recovery/<instanceId>/.
    // Scrittura generazionale verificata (contenuto + sha256 + metadati): restituisce true solo se verificata.
    static bool saveDraft(const RecoveredDraft &draft);
    static void removeDraft(const QString &instanceId, const QString &draftId);
    // Rimuove solo le bozze dell'istanza specificata (mai quelle non ancora recuperate di altre istanze).
    static void clearInstanceDrafts(const QString &instanceId);

    // Carica le bozze di istanze morte (o legacy) compatibili con projectDir (se vuoto: tutte).
    static QVector<RecoveredDraft> loadRecoverableDrafts(const QString &currentInstanceId,
                                                         const QString &projectDir = {},
                                                         const QString &filePathFilter = {});

    // Adotta una bozza recuperata sotto la nuova istanza in modo atomico:
    // scrive e verifica la nuova copia PRIMA di rimuovere l'originale; se fallisce lascia intatto l'originale (#9).
    static bool adoptDraft(const RecoveredDraft &oldDraft, const QString &newInstanceId);

    // Helper di compatibilità per i test esistenti
    static void removeDraft(const QString &draftId);
    static QVector<RecoveredDraft> loadAllDrafts();
    static void clearAllDrafts();
};
