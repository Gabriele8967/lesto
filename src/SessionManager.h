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
    QString draftId;
    QString filePath;   // vuoto se foglio senza nome
    QString languageId;
    QByteArray content;
    int cursorLine = 0;
    int cursorCol = 0;
};

// Gestisce progetti recenti (ultimi 3), ripristino sessione (schede, cursori,
// cartelle espanse) e recupero locale delle bozze dopo un arresto anomalo (spec §2, §4).
class SessionManager {
public:
    static QStringList recentProjects();
    static void addRecentProject(const QString &dirPath);

    static void saveProjectSession(const ProjectSessionState &state);
    static ProjectSessionState loadProjectSession(const QString &projectDir);

    static QString lastProjectDir();
    static void setLastProjectDir(const QString &dirPath);

    // Recupero bozze locale (~/.cache/lesto/recovery/)
    static QString recoveryDir();
    static void saveDraft(const RecoveredDraft &draft);
    static void removeDraft(const QString &draftId);
    static QVector<RecoveredDraft> loadAllDrafts();
    static void clearAllDrafts();

    // Flag per distinguere chiusura pulita da arresto anomalo
    static void markSessionRunning(bool running);
    static bool hadUncleanShutdown();
};
