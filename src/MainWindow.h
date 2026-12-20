#pragma once

#include "DocumentController.h"
#include "PreviewController.h"
#include "ProjectContext.h"
#include "ThemeManager.h"

#include <QDateTime>
#include <QFileSystemWatcher>
#include <QMainWindow>
#include <QTimer>
#include <QVector>

class BottomPanel;
class DiffView;
class FileExplorer;
class GitPanel;
class LanguageSelectorPopup;
class LatexEditor;
class LspClient;
class LspManager;
class PdfView;
class QuickOpenDialog;
class RunController;
class SearchPanel;
class SyncTexRunner;

class QActionGroup;
class QLabel;
class QMenu;
class QPlainTextEdit;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QToolButton;
class QWidget;

struct EditorTab {
    QString draftId;
    QString filePath;       // vuoto se foglio senza nome
    ProjectId ownerProjectId = 0;
    QString ownerProjectDir;
    bool isBuiltinSample = false;
    QString languageId;
    LatexEditor *editor = nullptr;
    bool isPreview = false;
    bool loaded = false;
    LoadState loadState = LoadState::Unloaded;
    quint64 loadGen = 0;
    TextEncoding encoding = TextEncoding::Utf8;
    bool hasBom = false;
    EolStyle eol = EolStyle::LF;
    bool decodeLossy = false;
    QString loadError;
    DiskVersion diskVersion;
    QDateTime diskMtime;
    QByteArray diskSnapshot;
    bool externalChanged = false;
    bool hasRecoveredDraft = false;
    QString runTarget;
    bool userChoseLanguage = false;
    bool proposalDismissed = false;
    QString proposedLanguageId;
    int savedPdfPage = 0;
    double savedPdfZoom = 1.0;
    bool savedPdfFitWidth = true;
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    enum class ViewMode { Split, SourceOnly, PdfOnly };
    enum class SidebarView { Files = 0, Search = 1, Git = 2 };

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Apre una cartella progetto (ripristina sessione, abilita albero e ricerca).
    void openFolder(const QString &dirPath, bool trusted = false);
    QString projectDir() const { return m_project ? m_project->canonicalRoot() : QString(); }
    bool isProjectTrusted() const { return m_project && m_project->isTrusted(); }

    // Apre un file in una scheda (lettura asincrona). trusted = abilita subito strumenti/compilazione.
    void openFile(const QString &path, bool trusted = false, bool preview = false, int targetLine = 0, int targetCol = 0);
    // Crea una nuova scheda vuota (Ctrl+N o "Nuova prova in…").
    LatexEditor *newUntitledTab(const QString &langId = {}, bool insertTemplate = false);

    // Gestione schede (pubbliche anche per test).
    int tabCount() const;
    int activeTabIndex() const;
    EditorTab *activeTab();
    const EditorTab *activeTab() const;
    EditorTab *tabAt(int index);
    void switchTabMru(bool reverse = false);
    void closeTab(int index);
    void setActiveTabLanguage(const QString &langId);
    void promotePreviewTab(int index);

    // Salvataggio e recupero.
    bool saveTab(int index, bool saveAs = false);
    DocumentController::SaveResult saveTabDirect(int index,
                                                 const QString &explicitTargetPath = {},
                                                 std::optional<DiskVersion> confirmedDiskOverwrite = std::nullopt,
                                                 bool allowOverwriteNewPath = false);
    bool reopenTabWithEncoding(int index, TextEncoding enc);
    void saveAll();
    void recoverDraftsIfAny(const QString &projectFilter = {}, const QString &fileFilter = {});
    void persistSession();
    QString instanceId() const { return m_instanceId; }
    DocumentController *documentController() const { return m_docs; }
    ProjectContext *projectContext() const { return m_project; }

    // Vista / pannelli.
    ViewMode viewMode() const { return m_viewMode; }
    void setViewMode(ViewMode mode);
    void setSidebarVisible(bool visible);
    bool sidebarVisible() const;
    void showSidebarView(SidebarView view);
    void setBottomPanelVisible(bool visible);
    bool bottomPanelVisible() const;
    void toggleBottomPanel();
    void stopExecution();
    void setAutoSaveBeforeRunForTest(bool on) { m_autoSaveBeforeRun = on; }
    void applyTheme();

    // Accessori (compatibili con fase 0 e test).
    LatexEditor *editor() const;
    PdfView *pdfView() const { return m_pdf; }
    PreviewController *preview() const { return m_preview; }
    FileExplorer *fileExplorer() const { return m_explorer; }
    SearchPanel *searchPanel() const { return m_searchPanel; }
    BottomPanel *bottomPanel() const { return m_bottomPanel; }
    RunController *runController() const { return m_runner; }
    LspManager *lspManager() const { return m_lsp; }
    GitPanel *gitPanel() const { return m_gitPanel; }
    DiffView *gitDiffView() const { return m_gitDiffView; }
    QString gitButtonText() const;
    QString statusText() const;
    QString errorText() const;
    bool fileLoaded() const;
    const CompileResult &lastResult() const { return m_lastResult; }
    void setSimulatedDelay(int ms);
    void setExportPathForTest(const QString &path) { m_exportPathOverride = path; }
    double lastPreviewMs() const { return m_lastVisibleMs; }
    quint64 lastShownRevision() const { return m_lastShownRev; }
    void exportPdf(); // Ctrl+E
    void openSampleLatexDocument();

    // Fase 3: LaTeX multi-file & SyncTeX (pubblici anche per test).
    void syncTexForwardAt(int line1Based, int col0Based, bool isAutomatic = false);
    void syncTexInverseAt(int page1Based, double xPt, double yPt);
    void setRememberedLatexMain(const QString &chapterRelPath, const QString &mainRelPath);
    QString currentLatexMainRelPath() const { return m_preview->mainRelPath(); }
    bool isSyncTexMapStale() const;
    SyncTexRunner *syncTex() const { return m_syncTex; }

signals:
    void fileOpened();
    void projectOpened(const QString &dirPath);
    void tabLanguageChanged(const QString &langId);

protected:
    void closeEvent(QCloseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    void buildUi();
    void buildMenus();
    void updateTopBar();
    void updateProjectMenu();
    void updateTabTitle(int index);
    void onCurrentTabChanged(int index);
    void onEditorRevisionChanged(EditorTab *tab, quint64 rev);
    void onDiskFileChanged(const QString &path);
    void showExternalChangeBanner(EditorTab *tab);
    void compareExternalChange(EditorTab *tab);
    void reloadTabFromDisk(EditorTab *tab);
    void onPathRenamed(const QString &oldPath, const QString &newPath);
    void onPathDeleted(const QString &absPath);
    void watchFile(const QString &absPath);
    void unwatchFile(const QString &absPath);
    void enforceSmallScreenRule();
    void openQuickOpen();
    void openLanguageSelector();
    void openNewJsonProfileDialog();
    void onRunOrCompile();
    void onResult(const CompileResult &r);
    void refreshStatus();
    void showDetails();
    void finishExport(const CompileResult &r);
    void loadBibKeysForTab(EditorTab *tab);
    void configureLatexProjectForTab(EditorTab *tab, bool interactiveAmbiguity = true);
    void chooseLatexMainDocumentInteractive();
    void updateSyncTexStaleIndicator();
    void setTrusted(bool trusted);
    void toggleSingleView();
    void scheduleDraftAutosave();
    void flushDraftAutosave();
    void scheduleSessionPersist();
    QHash<QString, QByteArray> openLatexOverlays() const;
    int findTabByPath(const QString &absPath) const;
    int findPreviewTab() const;
    EditorTab *tabForWidget(const QWidget *w) const;
    int visualIndexOfTab(const EditorTab *t) const;
    void updateEncodingBarForTab(EditorTab *tab);
    void recordMruTab(EditorTab *tab);
    void updateLatexVisibilityForCurrentTab();
    void ensureLspForTab(EditorTab *tab);
    void refreshCMakeTargetsAsync();
    void wireEditorSignals(EditorTab *tab);
    void notifyLspDidChange(EditorTab *tab);
    QString customRunCommandFor(const QString &langId) const;
    void setCustomRunCommandFor(const QString &langId, const QString &cmd);
    QString savedRunTargetFor(const QString &langId) const;
    void setSavedRunTargetFor(const QString &langId, const QString &target);

    // Controllori
    ProjectContext *m_project = nullptr;
    PreviewController *m_preview = nullptr;
    RunController *m_runner = nullptr;
    LspManager *m_lsp = nullptr;
    SyncTexRunner *m_syncTex = nullptr;
    QFileSystemWatcher m_fileWatcher;
    QTimer m_draftTimer;
    QTimer m_draftMaxWaitTimer;
    QTimer m_sessionTimer;
    QTimer m_lspChangeTimer;
    QString m_instanceId;

    // Layout principale
    QSplitter *m_outerSplit = nullptr;    // [sidebar | rightArea]
    QSplitter *m_verticalSplit = nullptr; // [workSplit | bottomPanel]
    QSplitter *m_workSplit = nullptr;     // [tabs | pdfPane]
    BottomPanel *m_bottomPanel = nullptr;
    QWidget *m_sidebarContainer = nullptr;
    QStackedWidget *m_sidebarStack = nullptr;
    FileExplorer *m_explorer = nullptr;
    SearchPanel *m_searchPanel = nullptr;
    GitPanel *m_gitPanel = nullptr;
    QWidget *m_diffPane = nullptr;
    QWidget *m_diffHeader = nullptr;
    QLabel *m_diffTitle = nullptr;
    DiffView *m_gitDiffView = nullptr;
    QToolButton *m_sbFilesBtn = nullptr;
    QToolButton *m_sbSearchBtn = nullptr;
    QToolButton *m_sbGitBtn = nullptr;

    QTabWidget *m_tabs = nullptr;
    QWidget *m_pdfPane = nullptr;
    QWidget *m_pdfHeader = nullptr;
    PdfView *m_pdf = nullptr;
    QToolButton *m_invertPdfBtn = nullptr;
    QToolButton *m_syncStaleBtn = nullptr;
    QToolButton *m_statusChip = nullptr;
    QLabel *m_pdfInfo = nullptr;

    // Barra superiore
    QToolButton *m_projectBtn = nullptr;
    QMenu *m_projectMenu = nullptr;
    QMenu *m_recentProjectsMenu = nullptr;
    QToolButton *m_langBtn = nullptr;
    QAction *m_runAction = nullptr;
    QToolButton *m_runBtn = nullptr;
    QToolButton *m_gitBtn = nullptr;

    // Banner informativi / conflitti / fiducia
    QWidget *m_trustBar = nullptr;
    QLabel *m_trustLabel = nullptr;
    QWidget *m_conflictBar = nullptr;
    QLabel *m_conflictLabel = nullptr;
    QWidget *m_toolWarningBar = nullptr;
    QLabel *m_toolWarningLabel = nullptr;
    QWidget *m_langProposalBar = nullptr;
    QLabel *m_langProposalLabel = nullptr;
    QToolButton *m_langProposalAcceptBtn = nullptr;
    QWidget *m_encodingBar = nullptr;
    QLabel *m_encodingLabel = nullptr;
    QToolButton *m_reopenWin1252Btn = nullptr;
    QToolButton *m_reopenLatin1Btn = nullptr;
    DocumentController *m_docs = nullptr;

    // Log / barra di stato
    QPlainTextEdit *m_logView = nullptr;
    QLabel *m_errorLabel = nullptr;
    QLabel *m_hintLabel = nullptr;
    QToolButton *m_onSaveButton = nullptr;
    QToolButton *m_logButton = nullptr;

    // Azioni / dialoghi
    QAction *m_slowAction = nullptr;
    QAction *m_invertPdfAction = nullptr;
    QAction *m_autoCloseAction = nullptr;
    QAction *m_sidebarAction = nullptr;
    QAction *m_bottomPanelAction = nullptr;
    QAction *m_stopAction = nullptr;
    QActionGroup *m_themeGroup = nullptr;
    QAction *m_themeLightAction = nullptr;
    QAction *m_themeDarkAction = nullptr;
    QAction *m_themeSystemAction = nullptr;

    QuickOpenDialog *m_quickOpen = nullptr;
    LanguageSelectorPopup *m_langPopup = nullptr;

    // Stato applicativo (senza ombre di ProjectContext né liste parallele all'ordine visivo)
    QStringList m_cachedCmakeTargets;
    QHash<const QWidget *, EditorTab *> m_tabsByWidget;
    QVector<EditorTab *> m_mruOrder;
    bool m_autoClosedSidebarForLatex = false;
    bool m_lastFailed = false;
    bool m_errorIsWarning = false;
    int m_errorLine = 0;
    QString m_errorFile;
    CompileResult m_lastResult;
    double m_lastVisibleMs = -1;
    quint64 m_lastShownRev = 0;
    QString m_displayedPdfPath;
    bool m_exportRequested = false;
    QString m_exportPathOverride;
    ViewMode m_viewMode = ViewMode::Split;
    QList<int> m_splitSizes;
    int m_lastSidebarWidth = 250;
    int m_lastBottomHeight = 230;
    int m_untitledCounter = 0;
    bool m_autoSaveBeforeRun = false;
};
