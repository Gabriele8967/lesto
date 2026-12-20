#pragma once

#include "DocumentController.h"
#include "DocumentDialogs.h"
#include "PreviewController.h"
#include "ProjectContext.h"
#include "ThemeManager.h"

#include <QMainWindow>

#include <functional>

class BottomPanel;
class DiffView;
class EditMenuController;
class EditorTabStrip;
class FileExplorer;
class FindReplaceBar;
class GitDiffPane;
class GitPanel;
class LanguageSelectorPopup;
class LatexCoordinator;
class LatexEditor;
class LspManager;
class MarkdownPreviewPane;
class NotificationBanners;
class PdfDocumentTab;
class PdfPreviewPane;
class PdfView;
class QuickOpenDialog;
class RunController;
class SearchPanel;
class SessionCoordinator;
class SyncTexRunner;
class WorkspaceRunCoordinator;
class WorkspaceSidebar;

class QLabel;
class QMenu;
class QPlainTextEdit;
class QSplitter;
class QToolButton;
class QVBoxLayout;

// Nessuno stato duplicato: ogni scheda corrisponde direttamente al DocumentRecord
// posseduto da DocumentController (docs/ARCHITETTURA.md §2–§3).
using EditorTab = DocumentRecord;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    enum class ViewMode { Split, SourceOnly, PdfOnly };
    enum class SidebarView { Files = 0, Search = 1, Git = 2 };

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void openFolder(const QString &dirPath, bool trusted = false);
    QString projectDir() const { return m_project ? m_project->canonicalRoot() : QString(); }
    bool isProjectTrusted() const { return m_project && m_project->isTrusted(); }

    void openFile(const QString &path, bool trusted = false, bool preview = false, int targetLine = 0, int targetCol = 0);
    LatexEditor *newUntitledTab(const QString &langId = {}, bool insertTemplate = false);

    int tabCount() const;
    int activeTabIndex() const;
    EditorTab *activeTab();
    const EditorTab *activeTab() const;
    EditorTab *tabAt(int index);
    void switchTabMru(bool reverse = false);
    void closeTab(int index);
    void setActiveTabLanguage(const QString &langId);
    void promotePreviewTab(int index);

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

    ViewMode viewMode() const { return m_viewMode; }
    void setViewMode(ViewMode mode);
    void setSidebarVisible(bool visible);
    bool sidebarVisible() const;
    void showSidebarView(SidebarView view);
    void setBottomPanelVisible(bool visible);
    bool bottomPanelVisible() const;
    void toggleBottomPanel();
    void stopExecution();
    void setAutoSaveBeforeRunForTest(bool on);
    void setSaveAsHooksForTest(std::function<QString(const QString &)> pickPath,
                               std::function<bool(const QString &)> confirmOverwrite);
    void setEncodingDiscardConfirmHookForTest(std::function<bool()> confirm);
    void setConflictActionHookForTest(std::function<int(const QString &diskText, const QString &bufText)> hook);
    void applyTheme();

    LatexEditor *editor() const;
    PdfDocumentTab *activePdfTab() const;
    MarkdownPreviewPane *markdownPreview() const { return m_mdPane; }
    FindReplaceBar *findReplaceBar() const { return m_findBar; }
    void openFindBar(bool replaceMode = false);
    void openGotoLineDialog();
    void restoreEditorFocus();
    PdfView *pdfView() const;
    PreviewController *preview() const;
    FileExplorer *fileExplorer() const;
    SearchPanel *searchPanel() const;
    BottomPanel *bottomPanel() const { return m_bottomPanel; }
    RunController *runController() const;
    LspManager *lspManager() const;
    GitPanel *gitPanel() const;
    DiffView *gitDiffView() const;
    QString gitButtonText() const;
    QString statusText() const;
    QString errorText() const;
    bool fileLoaded() const;
    const CompileResult &lastResult() const;
    void setSimulatedDelay(int ms);
    void setExportPathForTest(const QString &path);
    double lastPreviewMs() const;
    quint64 lastShownRevision() const;
    void exportPdf();
    void openSampleLatexDocument();

    void syncTexForwardAt(int line1Based, int col0Based, bool isAutomatic = false);
    void syncTexInverseAt(int page1Based, double xPt, double yPt);
    void setRememberedLatexMain(const QString &chapterRelPath, const QString &mainRelPath);
    QString currentLatexMainRelPath() const;
    bool isSyncTexMapStale() const;
    SyncTexRunner *syncTex() const;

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
    void wireCoordinators();
    void updateTopBar();
    void updateProjectMenu();
    void closeFolder();
    void onCurrentTabChanged(int index);
    void activateReadyDocument(DocumentRecord *d, bool interactiveAmbiguity);
    void updateBannersForDoc(const DocumentRecord *doc);
    void compareExternalChange(DocumentId id);
    void enforceSmallScreenRule();
    void openQuickOpen();
    void openLanguageSelector();
    FindReplaceBar *ensureFindBar();
    MarkdownPreviewPane *ensureMarkdownPane();
    bool activeTabIsMarkdown() const;
    void syncMarkdownPreviewForDoc(const DocumentRecord *d, bool immediate);
    void onRunOrCompile();
    void refreshStatus();
    void setTrusted(bool trusted);
    void toggleSingleView();
    void updateLatexVisibilityForCurrentTab();
    bool askProjectTrustInteractive();

    QString m_instanceId;
    ProjectContext *m_project = nullptr;
    DocumentController *m_docs = nullptr;
    class CursorStatus *m_cursorStatus = nullptr;
    LatexCoordinator *m_latex = nullptr;
    WorkspaceRunCoordinator *m_runCoord = nullptr;
    SessionCoordinator *m_session = nullptr;

    QSplitter *m_outerSplit = nullptr;
    QSplitter *m_verticalSplit = nullptr;
    QSplitter *m_workSplit = nullptr;
    WorkspaceSidebar *m_sidebar = nullptr;
    NotificationBanners *m_banners = nullptr;
    BottomPanel *m_bottomPanel = nullptr;

    QWidget *m_editorArea = nullptr;
    QVBoxLayout *m_editorAreaLayout = nullptr;
    FindReplaceBar *m_findBar = nullptr;
    EditMenuController *m_editMenu = nullptr;
    EditorTabStrip *m_tabs = nullptr;
    GitDiffPane *m_diffPane = nullptr;
    PdfPreviewPane *m_pdfPane = nullptr;
    MarkdownPreviewPane *m_mdPane = nullptr;
    QMetaObject::Connection m_mdScrollConn;
    bool m_syncingMdFromPreview = false;
    QPlainTextEdit *m_logView = nullptr;

    QToolButton *m_projectBtn = nullptr;
    QMenu *m_projectMenu = nullptr;
    QMenu *m_recentProjectsMenu = nullptr;
    QToolButton *m_langBtn = nullptr;
    QToolButton *m_runBtn = nullptr;
    QToolButton *m_gitBtn = nullptr;
    QAction *m_runAction = nullptr;
    QLabel *m_errorLabel = nullptr;
    QLabel *m_hintLabel = nullptr;
    QToolButton *m_onSaveButton = nullptr;
    QToolButton *m_logButton = nullptr;

    QAction *m_invertPdfAction = nullptr;
    QAction *m_wordWrapAction = nullptr;
    QAction *m_sidebarAction = nullptr;
    QAction *m_bottomPanelAction = nullptr;
    QAction *m_stopAction = nullptr;

    QuickOpenDialog *m_quickOpen = nullptr;
    LanguageSelectorPopup *m_langPopup = nullptr;

    bool m_autoClosedSidebarForLatex = false;
    ViewMode m_viewMode = ViewMode::Split;
    int m_lastSidebarWidth = 240;
    int m_lastBottomHeight = 200;

    DocumentDialogs::Hooks m_dialogHooks;
};
