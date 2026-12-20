#include "MainWindow.h"

#include "BottomPanel.h"
#include "Clock.h"
#include "DiffView.h"
#include "FileExplorer.h"
#include "GitPanel.h"
#include "ItalianDialogs.h"
#include "LanguageDetector.h"
#include "LanguageProfile.h"
#include "LanguageSelector.h"
#include "LatexContext.h"
#include "LatexEditor.h"
#include "LatexProject.h"
#include "LspClient.h"
#include "PdfView.h"
#include "QuickOpenDialog.h"
#include "RunController.h"
#include "SearchPanel.h"
#include "SessionManager.h"
#include "SyncTex.h"
#include "TerminalWidget.h"
#include "TimingLog.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace {
constexpr int kMinSplitHalfPx = 440; // Regola schermi piccoli (spec §2)
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    m_instanceId = SessionManager::createInstanceId();
    SessionManager::registerInstance(m_instanceId);
    m_project = new ProjectContext(this);
    m_docs = new DocumentController(m_instanceId, this);
    m_preview = new PreviewController(this);
    m_lsp = new LspManager(this);
    m_syncTex = new SyncTexRunner(this);
    buildUi();
    buildMenus();
    m_runner = new RunController(m_bottomPanel, this);

    connect(m_syncTex, &SyncTexRunner::forwardReady, this, [this](const SyncTexForwardResult &r) {
        if (r.ok) {
            m_pdf->highlightPdfRect(r.page1Based, r.pdfPointRect, true);
            statusBar()->showMessage(tr("SyncTeX: pagina %1").arg(r.page1Based), 2500);
        } else if (!r.error.isEmpty()) {
            statusBar()->showMessage(r.error, 3000);
        }
    });
    connect(m_syncTex, &SyncTexRunner::inverseReady, this, [this](const SyncTexInverseResult &r) {
        if (r.ok && QFileInfo::exists(r.absSourcePath)) {
            openFile(r.absSourcePath, m_trusted, false, r.line1Based, r.col0Based);
            statusBar()->showMessage(tr("SyncTeX: %1, riga %2").arg(QFileInfo(r.absSourcePath).fileName()).arg(r.line1Based), 2500);
        } else if (!r.error.isEmpty()) {
            statusBar()->showMessage(r.error, 3000);
        }
    });
    connect(m_pdf, &PdfView::syncTexClicked, this, &MainWindow::syncTexInverseAt);

    connect(m_lsp, &LspManager::diagnosticsReady, this, [this](const QString &absPath, const QVector<EditorDiagnostic> &diags) {
        const int idx = findTabByPath(absPath);
        if (EditorTab *t = tabAt(idx); t && t->editor && !t->editor->isLatex())
            t->editor->setDiagnostics(diags);
    });
    connect(m_lsp, &LspManager::completionReady, this,
            [this](const QString &absPath, quint64 rev, int cursorPos, const QVector<LspCompletionItem> &items) {
                const int idx = findTabByPath(absPath);
                if (EditorTab *t = tabAt(idx); t && t->editor)
                    t->editor->mergeLspCompletions(rev, cursorPos, items);
            });
    connect(m_lsp, &LspManager::hoverReady, this,
            [this](const QString &absPath, quint64, const QString &text, const QPoint &globalPos) {
                EditorTab *t = activeTab();
                if (t && t->filePath == absPath)
                    QToolTip::showText(globalPos, text, t->editor);
            });
    connect(m_lsp, &LspManager::definitionReady, this, [this](const QString &targetPath, int line1, int col0) {
        if (QFileInfo::exists(targetPath))
            openFile(targetPath, m_trusted, false, line1, col0);
    });

    m_lspChangeTimer.setSingleShot(true);
    m_lspChangeTimer.setInterval(150);
    connect(&m_lspChangeTimer, &QTimer::timeout, this, [this] {
        if (EditorTab *t = activeTab())
            notifyLspDidChange(t);
    });

    m_preview->setSourceProvider([this] {
        EditorTab *t = activeTab();
        return (t && t->editor) ? t->editor->utf8Text() : QByteArray();
    });
    m_preview->setOverlaysProvider([this] { return openLatexOverlays(); });

    connect(m_preview, &PreviewController::stateChanged, this, &MainWindow::refreshStatus);
    connect(m_preview, &PreviewController::resultReady, this, &MainWindow::onResult);
    connect(m_preview, &PreviewController::slowCompilesDetected, this, [this](bool slow) {
        m_hintLabel->setText(slow ? tr("Le compilazioni superano 1 s: pausa portata a %1 ms.").arg(m_preview->debounceMs())
                                  : QString());
        m_hintLabel->setVisible(slow);
        m_onSaveButton->setVisible(slow || m_preview->mode() == PreviewController::Mode::OnSave);
    });
    connect(m_pdf, &PdfView::revisionShown, this, [this](quint64 rev, double editedAt, double shownAt) {
        m_lastShownRev = rev;
        m_lastVisibleMs = editedAt > 0 ? shownAt - editedAt : -1;
        updateSyncTexStaleIndicator();
        refreshStatus();
    });
    connect(m_pdf->verticalScrollBar(), &QScrollBar::valueChanged, this, &MainWindow::refreshStatus);
    connect(m_pdf, &PdfView::loadFailed, this, [this](quint64 rev, const QString &err) {
        m_errorLabel->setText(tr("Revisione %1: %2").arg(rev).arg(err));
        m_errorLabel->show();
    });

    connect(&m_fileWatcher, &QFileSystemWatcher::fileChanged, this, &MainWindow::onDiskFileChanged);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &MainWindow::applyTheme);
    connect(&LanguageRegistry::instance(), &LanguageRegistry::toolsChanged, this, &MainWindow::updateTopBar);

    m_draftTimer.setSingleShot(true);
    m_draftTimer.setInterval(800);
    connect(&m_draftTimer, &QTimer::timeout, this, &MainWindow::flushDraftAutosave);

    // I8 (#12): max-wait 5 s mai azzerato dalla digitazione continua
    m_draftMaxWaitTimer.setSingleShot(true);
    m_draftMaxWaitTimer.setInterval(5000);
    connect(&m_draftMaxWaitTimer, &QTimer::timeout, this, &MainWindow::flushDraftAutosave);

    m_sessionTimer.setSingleShot(true);
    m_sessionTimer.setInterval(800);
    connect(&m_sessionTimer, &QTimer::timeout, this, &MainWindow::persistSession);

    // Carica opzione PDF invertito (bianca di default!)
    QSettings s;
    const bool invPdf = s.value(QStringLiteral("pdf/invertPages"), false).toBool();
    m_pdf->setInvertPages(invPdf);
    m_invertPdfAction->setChecked(invPdf);
    m_invertPdfBtn->setChecked(invPdf);

    // All'avvio senza progetto: foglio vuoto pronto subito (nessuna pagina di benvenuto, spec §2)
    newUntitledTab(QStringLiteral("text"));
    setSidebarVisible(false);
    applyTheme();
    updateTopBar();
    updateProjectMenu();
}

MainWindow::~MainWindow()
{
    m_draftTimer.stop();
    m_draftMaxWaitTimer.stop();
    m_sessionTimer.stop();
}

void MainWindow::buildUi()
{
    resize(1280, 800);
    setWindowTitle(QStringLiteral("Lesto"));

    // -------------------------------------------------------- Barra superiore (spec §2)
    auto *top = addToolBar(tr("Principale"));
    top->setMovable(false);
    top->setFloatable(false);

    m_projectBtn = new QToolButton;
    m_projectBtn->setText(tr("Nessun progetto ▾"));
    m_projectBtn->setPopupMode(QToolButton::InstantPopup);
    m_projectBtn->setStyleSheet(QStringLiteral("font-weight: 600;"));
    m_projectMenu = new QMenu(m_projectBtn);
    m_projectBtn->setMenu(m_projectMenu);
    top->addWidget(m_projectBtn);

    m_langBtn = new QToolButton;
    m_langBtn->setText(tr("Testo semplice ▾"));
    m_langBtn->setToolTip(tr("Cambia linguaggio, nuova prova o configura strumenti (Ctrl+L)"));
    connect(m_langBtn, &QToolButton::clicked, this, &MainWindow::openLanguageSelector);
    top->addWidget(m_langBtn);

    m_runAction = new QAction(tr("Esegui"), this);
    m_runAction->setShortcut(Qt::Key_F5);
    m_runAction->setToolTip(tr("Esegui il programma o compila il documento LaTeX (F5)"));
    connect(m_runAction, &QAction::triggered, this, &MainWindow::onRunOrCompile);
    top->addAction(m_runAction);
    if (auto *b = qobject_cast<QToolButton *>(top->widgetForAction(m_runAction))) {
        m_runBtn = b;
        m_runBtn->setProperty("primary", true);
    }

    m_gitBtn = new QToolButton;
    m_gitBtn->setText(tr("Git"));
    m_gitBtn->setToolTip(tr("Apri pannello Git (Ctrl+Shift+G)"));
    connect(m_gitBtn, &QToolButton::clicked, this, [this] {
        if (sidebarVisible() && m_sidebarStack->currentIndex() == int(SidebarView::Git))
            setSidebarVisible(false);
        else
            showSidebarView(SidebarView::Git);
    });
    top->addWidget(m_gitBtn);

    // -------------------------------------------------------- Area centrale
    auto *central = new QWidget;
    auto *cl = new QVBoxLayout(central);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(0);

    // Banner fiducia progetto
    m_trustBar = new QWidget;
    auto *tl = new QHBoxLayout(m_trustBar);
    tl->setContentsMargins(10, 4, 10, 4);
    m_trustLabel = new QLabel(tr("Progetto aperto in sola modifica: compilazione ed esecuzione sono disattivate finché non le abiliti."));
    tl->addWidget(m_trustLabel, 1);
    auto *trustBtn = new QToolButton;
    trustBtn->setText(tr("Abilita strumenti del progetto"));
    connect(trustBtn, &QToolButton::clicked, this, [this] { setTrusted(true); });
    tl->addWidget(trustBtn);
    m_trustBar->hide();
    cl->addWidget(m_trustBar);

    // Banner modifiche esterne sul disco (spec §4)
    m_conflictBar = new QWidget;
    auto *cfl = new QHBoxLayout(m_conflictBar);
    cfl->setContentsMargins(10, 4, 10, 4);
    m_conflictLabel = new QLabel(tr("Il file è stato modificato sul disco da un programma esterno."));
    cfl->addWidget(m_conflictLabel, 1);
    auto *cmpBtn = new QToolButton;
    cmpBtn->setText(tr("Confronta…"));
    connect(cmpBtn, &QToolButton::clicked, this, [this] {
        if (EditorTab *t = activeTab())
            compareExternalChange(t);
    });
    auto *reloadBtn = new QToolButton;
    reloadBtn->setText(tr("Ricarica dal disco"));
    connect(reloadBtn, &QToolButton::clicked, this, [this] {
        if (EditorTab *t = activeTab())
            reloadTabFromDisk(t);
    });
    auto *keepBtn = new QToolButton;
    keepBtn->setText(tr("Ignora"));
    connect(keepBtn, &QToolButton::clicked, this, [this] {
        if (EditorTab *t = activeTab()) {
            t->externalChanged = false;
            m_conflictBar->hide();
        }
    });
    cfl->addWidget(cmpBtn);
    cfl->addWidget(reloadBtn);
    cfl->addWidget(keepBtn);
    m_conflictBar->hide();
    cl->addWidget(m_conflictBar);

    // Banner strumento assente (spec §3)
    m_toolWarningBar = new QWidget;
    auto *twl = new QHBoxLayout(m_toolWarningBar);
    twl->setContentsMargins(10, 3, 10, 3);
    m_toolWarningLabel = new QLabel;
    twl->addWidget(m_toolWarningLabel, 1);
    auto *cfgToolBtn = new QToolButton;
    cfgToolBtn->setText(tr("Configura"));
    connect(cfgToolBtn, &QToolButton::clicked, this, [this] {
        if (EditorTab *t = activeTab()) {
            if (!m_langPopup)
                m_langPopup = new LanguageSelectorPopup(this);
            m_langPopup->openToolConfigDialog(t->languageId, this);
            updateTopBar();
        }
    });
    auto *dismissWarn = new QToolButton;
    dismissWarn->setText(QStringLiteral("×"));
    connect(dismissWarn, &QToolButton::clicked, m_toolWarningBar, &QWidget::hide);
    twl->addWidget(cfgToolBtn);
    twl->addWidget(dismissWarn);
    m_toolWarningBar->hide();
    cl->addWidget(m_toolWarningBar);

    // Banner discreto proposta linguaggio dal contenuto per fogli senza nome
    m_langProposalBar = new QWidget;
    auto *lpl = new QHBoxLayout(m_langProposalBar);
    lpl->setContentsMargins(10, 3, 10, 3);
    m_langProposalLabel = new QLabel;
    lpl->addWidget(m_langProposalLabel, 1);
    m_langProposalAcceptBtn = new QToolButton;
    connect(m_langProposalAcceptBtn, &QToolButton::clicked, this, [this] {
        if (EditorTab *t = activeTab(); t && !t->proposedLanguageId.isEmpty()) {
            const QString id = t->proposedLanguageId;
            t->proposedLanguageId.clear();
            m_langProposalBar->hide();
            setActiveTabLanguage(id);
        }
    });
    auto *dismissProp = new QToolButton;
    dismissProp->setText(tr("Ignora"));
    connect(dismissProp, &QToolButton::clicked, this, [this] {
        if (EditorTab *t = activeTab()) {
            t->proposalDismissed = true;
            t->proposedLanguageId.clear();
        }
        m_langProposalBar->hide();
    });
    lpl->addWidget(m_langProposalAcceptBtn);
    lpl->addWidget(dismissProp);
    m_langProposalBar->hide();
    cl->addWidget(m_langProposalBar);

    // Banner errore caricamento / codifica con perdita (#3, #8)
    m_encodingBar = new QWidget;
    auto *ebl = new QHBoxLayout(m_encodingBar);
    ebl->setContentsMargins(10, 4, 10, 4);
    m_encodingLabel = new QLabel;
    ebl->addWidget(m_encodingLabel, 1);
    m_reopenWin1252Btn = new QToolButton;
    m_reopenWin1252Btn->setText(tr("Riapri in Windows-1252"));
    connect(m_reopenWin1252Btn, &QToolButton::clicked, this, [this] {
        reopenTabWithEncoding(activeTabIndex(), TextEncoding::Windows1252);
    });
    m_reopenLatin1Btn = new QToolButton;
    m_reopenLatin1Btn->setText(tr("Riapri in ISO-8859-1"));
    connect(m_reopenLatin1Btn, &QToolButton::clicked, this, [this] {
        reopenTabWithEncoding(activeTabIndex(), TextEncoding::Latin1);
    });
    ebl->addWidget(m_reopenWin1252Btn);
    ebl->addWidget(m_reopenLatin1Btn);
    m_encodingBar->hide();
    cl->addWidget(m_encodingBar);

    // Splitter esterno: [barra laterale | area di lavoro]
    m_outerSplit = new QSplitter(Qt::Horizontal);
    m_outerSplit->setChildrenCollapsible(false);

    // Barra laterale sinistra: una vista alla volta (File / Ricerca / Git)
    m_sidebarContainer = new QWidget;
    m_sidebarContainer->setMinimumWidth(190);
    auto *sbl = new QVBoxLayout(m_sidebarContainer);
    sbl->setContentsMargins(0, 0, 0, 0);
    sbl->setSpacing(0);

    auto *sbSwitch = new QWidget;
    auto *swl = new QHBoxLayout(sbSwitch);
    swl->setContentsMargins(4, 3, 4, 3);
    swl->setSpacing(2);
    m_sbFilesBtn = new QToolButton;
    m_sbFilesBtn->setText(tr("File"));
    m_sbFilesBtn->setCheckable(true);
    m_sbFilesBtn->setChecked(true);
    m_sbSearchBtn = new QToolButton;
    m_sbSearchBtn->setText(tr("Cerca"));
    m_sbSearchBtn->setCheckable(true);
    m_sbGitBtn = new QToolButton;
    m_sbGitBtn->setText(tr("Git"));
    m_sbGitBtn->setCheckable(true);
    auto *sbCloseBtn = new QToolButton;
    sbCloseBtn->setText(QStringLiteral("×"));
    sbCloseBtn->setToolTip(tr("Chiudi barra laterale (Ctrl+B)"));
    swl->addWidget(m_sbFilesBtn);
    swl->addWidget(m_sbSearchBtn);
    swl->addWidget(m_sbGitBtn);
    swl->addStretch();
    swl->addWidget(sbCloseBtn);
    sbl->addWidget(sbSwitch);

    m_sidebarStack = new QStackedWidget;
    m_explorer = new FileExplorer;
    m_searchPanel = new SearchPanel;
    m_gitPanel = new GitPanel;

    m_sidebarStack->addWidget(m_explorer);
    m_sidebarStack->addWidget(m_searchPanel);
    m_sidebarStack->addWidget(m_gitPanel);
    sbl->addWidget(m_sidebarStack, 1);

    connect(m_gitPanel, &GitPanel::enableProjectTrustRequested, this, [this] { setTrusted(true); });
    connect(m_gitPanel, &GitPanel::statusSummaryChanged, this, [this](const QString &branch, int count, bool isRepo) {
        if (!isRepo) {
            m_gitBtn->setText(tr("Git"));
        } else if (count > 0) {
            m_gitBtn->setText(tr("Git · %1 · %2").arg(branch.isEmpty() ? QStringLiteral("HEAD") : branch).arg(count));
        } else {
            m_gitBtn->setText(tr("Git · %1").arg(branch.isEmpty() ? QStringLiteral("HEAD") : branch));
        }
    });
    connect(m_gitPanel, &GitPanel::showDiffRequested, this,
            [this](const QString &relPath, const QString &stagedDiff, const QString &unstagedDiff) {
                m_diffTitle->setText(tr("Differenze Git — %1").arg(relPath));
                m_gitDiffView->setUnifiedDiff(relPath, stagedDiff, unstagedDiff);
                m_diffPane->show();
            });
    connect(m_gitPanel, &GitPanel::openClonedFolderRequested, this, [this](const QString &dirPath) {
        openFolder(dirPath, false);
    });

    connect(m_sbFilesBtn, &QToolButton::clicked, this, [this] { showSidebarView(SidebarView::Files); });
    connect(m_sbSearchBtn, &QToolButton::clicked, this, [this] { showSidebarView(SidebarView::Search); });
    connect(m_sbGitBtn, &QToolButton::clicked, this, [this] { showSidebarView(SidebarView::Git); });
    connect(sbCloseBtn, &QToolButton::clicked, this, [this] { setSidebarVisible(false); });

    connect(m_explorer, &FileExplorer::fileSingleClicked, this, [this](const QString &p) {
        openFile(p, m_trusted, true);
    });
    connect(m_explorer, &FileExplorer::fileDoubleClicked, this, [this](const QString &p) {
        openFile(p, m_trusted, false);
    });
    connect(m_explorer, &FileExplorer::fileCreated, this, [this](const QString &p) {
        openFile(p, m_trusted, false);
    });
    connect(m_explorer, &FileExplorer::pathRenamed, this, &MainWindow::onPathRenamed);
    connect(m_explorer, &FileExplorer::pathDeleted, this, &MainWindow::onPathDeleted);
    connect(m_explorer, &FileExplorer::openTerminalRequested, this, [this](const QString &dirPath) {
        setBottomPanelVisible(true);
        m_bottomPanel->openTerminalInDir(dirPath);
    });

    connect(m_searchPanel, &SearchPanel::matchActivated, this, [this](const QString &p, int line, int col) {
        openFile(p, m_trusted, false, line, col);
    });

    m_outerSplit->addWidget(m_sidebarContainer);

    // Splitter di lavoro: [schede editor | pannello PDF]
    m_workSplit = new QSplitter(Qt::Horizontal);
    m_workSplit->setChildrenCollapsible(false);

    m_tabs = new QTabWidget;
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setUsesScrollButtons(true);
    m_tabs->setMinimumWidth(200);
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_tabs->tabBar(), &QTabBar::tabMoved, this, [this](int from, int to) {
        if (from >= 0 && from < m_tabList.size() && to >= 0 && to < m_tabList.size())
            m_tabList.move(from, to);
        scheduleSessionPersist();
    });
    connect(m_tabs->tabBar(), &QTabBar::tabBarDoubleClicked, this, [this](int idx) {
        if (idx >= 0)
            promotePreviewTab(idx);
    });
    m_workSplit->addWidget(m_tabs);

    // Pannello Differenze Git (aperto al clic su un file nel pannello Git)
    m_diffPane = new QWidget;
    auto *diffLayout = new QVBoxLayout(m_diffPane);
    diffLayout->setContentsMargins(0, 0, 0, 0);
    diffLayout->setSpacing(0);
    m_diffHeader = new QWidget;
    auto *dhl = new QHBoxLayout(m_diffHeader);
    dhl->setContentsMargins(8, 3, 6, 3);
    m_diffTitle = new QLabel(tr("Differenze Git"));
    m_diffTitle->setStyleSheet(QStringLiteral("font-weight: 600;"));
    dhl->addWidget(m_diffTitle, 1);
    auto *diffClose = new QToolButton;
    diffClose->setText(QStringLiteral("×"));
    diffClose->setToolTip(tr("Chiudi vista differenze"));
    connect(diffClose, &QToolButton::clicked, m_diffPane, &QWidget::hide);
    dhl->addWidget(diffClose);
    diffLayout->addWidget(m_diffHeader);
    m_gitDiffView = new DiffView;
    m_gitDiffView->setMinimumWidth(260);
    diffLayout->addWidget(m_gitDiffView, 1);
    m_diffPane->hide();
    m_workSplit->addWidget(m_diffPane);

    // Pannello PDF (destra)
    m_pdfPane = new QWidget;
    auto *pdfLayout = new QVBoxLayout(m_pdfPane);
    pdfLayout->setContentsMargins(0, 0, 0, 0);
    pdfLayout->setSpacing(0);
    m_pdfHeader = new QWidget;
    auto *hl = new QHBoxLayout(m_pdfHeader);
    hl->setContentsMargins(8, 3, 8, 3);
    m_statusChip = new QToolButton;
    m_statusChip->setAutoRaise(true);
    m_statusChip->setToolTip(tr("Clic per i dettagli della compilazione"));
    connect(m_statusChip, &QToolButton::clicked, this, &MainWindow::showDetails);
    hl->addWidget(m_statusChip);
    m_syncStaleBtn = new QToolButton;
    m_syncStaleBtn->setText(tr("Mappa SyncTeX vecchia · Aggiorna"));
    m_syncStaleBtn->setToolTip(tr("Il sorgente è cambiato dopo l'ultimo PDF: clicca per aggiornare SyncTeX"));
    m_syncStaleBtn->hide();
    connect(m_syncStaleBtn, &QToolButton::clicked, this, [this] { m_preview->requestDraftNow(); });
    hl->addWidget(m_syncStaleBtn);
    hl->addStretch();
    m_invertPdfBtn = new QToolButton;
    m_invertPdfBtn->setText(tr("Inverti pagina"));
    m_invertPdfBtn->setCheckable(true);
    m_invertPdfBtn->setToolTip(tr("Inverti i colori della pagina PDF (bianca per impostazione predefinita)"));
    connect(m_invertPdfBtn, &QToolButton::toggled, this, [this](bool on) {
        m_pdf->setInvertPages(on);
        if (m_invertPdfAction) {
            QSignalBlocker b(m_invertPdfAction);
            m_invertPdfAction->setChecked(on);
        }
        QSettings s;
        s.setValue(QStringLiteral("pdf/invertPages"), on);
    });
    hl->addWidget(m_invertPdfBtn);
    m_pdfInfo = new QLabel;
    hl->addWidget(m_pdfInfo);
    pdfLayout->addWidget(m_pdfHeader);
    m_pdf = new PdfView;
    m_pdf->setMinimumWidth(200);
    pdfLayout->addWidget(m_pdf, 1);
    m_workSplit->addWidget(m_pdfPane);
    m_workSplit->setStretchFactor(0, 1);
    m_workSplit->setStretchFactor(1, 1);
    m_workSplit->setStretchFactor(2, 1);
    m_pdfPane->hide();

    m_verticalSplit = new QSplitter(Qt::Vertical);
    m_verticalSplit->setChildrenCollapsible(false);
    m_verticalSplit->addWidget(m_workSplit);

    m_bottomPanel = new BottomPanel;
    m_bottomPanel->setMinimumHeight(110);
    m_bottomPanel->hide();
    connect(m_bottomPanel, &BottomPanel::stopRunRequested, this, &MainWindow::stopExecution);
    connect(m_bottomPanel, &BottomPanel::closeRequested, this, [this] { setBottomPanelVisible(false); });
    connect(m_bottomPanel, &BottomPanel::errorLocationClicked, this, [this](const QString &file, int line, int col) {
        openFile(file, m_trusted, false, line, col);
    });
    m_verticalSplit->addWidget(m_bottomPanel);
    m_verticalSplit->setStretchFactor(0, 1);
    m_verticalSplit->setStretchFactor(1, 0);

    m_outerSplit->addWidget(m_verticalSplit);
    m_outerSplit->setStretchFactor(0, 0);
    m_outerSplit->setStretchFactor(1, 1);

    cl->addWidget(m_outerSplit, 1);

    // Log LaTeX su richiesta
    m_logView = new QPlainTextEdit;
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(10000);
    m_logView->setFont(QFont(QStringLiteral("monospace"), 9));
    m_logView->setMinimumHeight(120);
    m_logView->hide();
    cl->addWidget(m_logView);

    setCentralWidget(central);

    // Barra di stato
    m_errorLabel = new QLabel;
    m_errorLabel->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
    connect(m_errorLabel, &QLabel::linkActivated, this, [this](const QString &) {
        if (!m_errorFile.isEmpty() && !m_projectDir.isEmpty()) {
            const QString target = QDir(m_projectDir).filePath(m_errorFile);
            if (QFileInfo::exists(target)) {
                openFile(target, m_trusted, false, m_errorLine, 0);
                return;
            }
        }
        if (LatexEditor *ed = editor())
            ed->goToLine(m_errorLine);
    });
    statusBar()->addWidget(m_errorLabel, 1);

    m_hintLabel = new QLabel;
    m_hintLabel->hide();
    statusBar()->addPermanentWidget(m_hintLabel);

    m_onSaveButton = new QToolButton;
    m_onSaveButton->setText(tr("Aggiorna al salvataggio"));
    m_onSaveButton->setCheckable(true);
    m_onSaveButton->hide();
    connect(m_onSaveButton, &QToolButton::toggled, this, [this](bool on) {
        m_preview->setMode(on ? PreviewController::Mode::OnSave : PreviewController::Mode::Live);
        refreshStatus();
    });
    statusBar()->addPermanentWidget(m_onSaveButton);

    m_logButton = new QToolButton;
    m_logButton->setText(tr("Log"));
    m_logButton->setCheckable(true);
    connect(m_logButton, &QToolButton::toggled, this, [this](bool on) {
        m_logView->setVisible(on);
        if (on)
            m_logView->setPlainText(m_lastResult.log);
    });
    statusBar()->addPermanentWidget(m_logButton);

    // Scorciatoie globali
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_L), this), &QShortcut::activated, this, &MainWindow::openLanguageSelector);
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_P), this), &QShortcut::activated, this, &MainWindow::openQuickOpen);
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Tab), this), &QShortcut::activated, this, [this] { switchTabMru(false); });
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), this), &QShortcut::activated, this,
            [this] { switchTabMru(true); });
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Backtab), this), &QShortcut::activated, this,
            [this] { switchTabMru(true); });
}

void MainWindow::buildMenus()
{
    auto *file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("Nuovo foglio"), this, [this] { newUntitledTab(QStringLiteral("text")); })
        ->setShortcut(QKeySequence::New);
    file->addAction(tr("Apri file…"), this, [this] {
        const QString start = !m_projectDir.isEmpty() ? m_projectDir
                              : (activeTab() && !activeTab()->filePath.isEmpty() ? QFileInfo(activeTab()->filePath).absolutePath()
                                                                                 : QDir::currentPath());
        const QString p = QFileDialog::getOpenFileName(this, tr("Apri file"), start);
        if (!p.isEmpty())
            openFile(p);
    })->setShortcut(QKeySequence::Open);
    file->addAction(tr("Apri cartella…"), this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("Apri cartella progetto"),
                                                            m_projectDir.isEmpty() ? QDir::currentPath() : m_projectDir);
        if (!d.isEmpty())
            openFolder(d);
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    m_recentProjectsMenu = file->addMenu(tr("Progetti recenti"));
    file->addAction(tr("Apri documento di prova LaTeX"), this, &MainWindow::openSampleLatexDocument);
    file->addSeparator();
    file->addAction(tr("Salva"), this, [this] { saveTab(activeTabIndex(), false); })->setShortcut(QKeySequence::Save);
    file->addAction(tr("Salva con nome…"), this, [this] { saveTab(activeTabIndex(), true); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    file->addAction(tr("Salva tutto"), this, &MainWindow::saveAll);
    file->addAction(tr("Esporta PDF…"), this, &MainWindow::exportPdf)->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    file->addSeparator();
    file->addAction(tr("Chiudi scheda"), this, [this] { closeTab(activeTabIndex()); })->setShortcut(QKeySequence::Close);
    file->addAction(tr("Esci"), this, &QWidget::close)->setShortcut(QKeySequence::Quit);

    auto *edit = menuBar()->addMenu(tr("&Modifica"));
    edit->addAction(tr("Cerca file (Ctrl+P)…"), this, &MainWindow::openQuickOpen);
    edit->addAction(tr("Cerca nel progetto…"), this, [this] {
        showSidebarView(SidebarView::Search);
        m_searchPanel->focusSearchInput(editor() ? editor()->selectedText() : QString());
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    edit->addAction(tr("Cambia linguaggio…"), this, &MainWindow::openLanguageSelector);
    edit->addAction(tr("Commenta / Scommenta"), this, [this] {
        if (LatexEditor *ed = editor())
            ed->toggleComment();
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Slash));
    m_autoCloseAction = edit->addAction(tr("Chiusura automatica parentesi e virgolette"));
    m_autoCloseAction->setCheckable(true);
    m_autoCloseAction->setChecked(QSettings().value(QStringLiteral("editor/autoClose"), true).toBool());
    connect(m_autoCloseAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("editor/autoClose"), on);
        for (EditorTab *t : m_tabList)
            if (t->editor)
                t->editor->setAutoCloseEnabled(on);
    });
    edit->addAction(tr("Inserisci modello minimo"), this, [this] {
        EditorTab *t = activeTab();
        if (!t || !t->editor)
            return;
        if (const LanguageProfile *p = LanguageRegistry::instance().findById(t->languageId)) {
            if (!p->templateCode.isEmpty()) {
                t->editor->setText(p->templateCode);
                promotePreviewTab(activeTabIndex());
            }
        }
    });

    auto *view = menuBar()->addMenu(tr("&Vista"));
    m_sidebarAction = view->addAction(tr("Barra laterale"));
    m_sidebarAction->setCheckable(true);
    m_sidebarAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    connect(m_sidebarAction, &QAction::triggered, this, &MainWindow::setSidebarVisible);

    view->addAction(tr("Esplora file"), this, [this] { showSidebarView(SidebarView::Files); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
    view->addAction(tr("Git"), this, [this] { showSidebarView(SidebarView::Git); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G));
    m_bottomPanelAction = view->addAction(tr("Pannello inferiore (Terminale / Esecuzione)"));
    m_bottomPanelAction->setCheckable(true);
    m_bottomPanelAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_J));
    connect(m_bottomPanelAction, &QAction::triggered, this, &MainWindow::setBottomPanelVisible);
    m_stopAction = view->addAction(tr("Ferma esecuzione"), this, &MainWindow::stopExecution);
    m_stopAction->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F5));
    view->addSeparator();
    view->addAction(tr("Alterna sorgente / PDF"), this, &MainWindow::toggleSingleView)->setShortcut(Qt::Key_F6);
    view->addAction(tr("Ripristina le due metà"), this, [this] { setViewMode(ViewMode::Split); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backslash));
    view->addAction(tr("Adatta PDF alla larghezza"), this, [this] { m_pdf->setFitWidth(); });
    m_invertPdfAction = view->addAction(tr("Inverti colori pagina PDF"));
    m_invertPdfAction->setCheckable(true);
    connect(m_invertPdfAction, &QAction::toggled, this, [this](bool on) {
        m_pdf->setInvertPages(on);
        if (m_invertPdfBtn) {
            QSignalBlocker b(m_invertPdfBtn);
            m_invertPdfBtn->setChecked(on);
        }
        QSettings s;
        s.setValue(QStringLiteral("pdf/invertPages"), on);
    });
    view->addSeparator();

    // Sottomenu Tema: Chiaro / Scuro / Segui il sistema
    auto *themeMenu = view->addMenu(tr("Tema"));
    m_themeGroup = new QActionGroup(this);
    m_themeGroup->setExclusive(true);
    m_themeLightAction = themeMenu->addAction(tr("Chiaro"));
    m_themeDarkAction = themeMenu->addAction(tr("Scuro"));
    m_themeSystemAction = themeMenu->addAction(tr("Segui il sistema"));
    for (QAction *a : {m_themeLightAction, m_themeDarkAction, m_themeSystemAction}) {
        a->setCheckable(true);
        m_themeGroup->addAction(a);
    }
    const auto syncThemeChecks = [this] {
        const auto m = ThemeManager::instance().mode();
        m_themeLightAction->setChecked(m == ThemeManager::Mode::Light);
        m_themeDarkAction->setChecked(m == ThemeManager::Mode::Dark);
        m_themeSystemAction->setChecked(m == ThemeManager::Mode::System);
    };
    syncThemeChecks();
    connect(m_themeLightAction, &QAction::triggered, this, [] { ThemeManager::instance().setMode(ThemeManager::Mode::Light); });
    connect(m_themeDarkAction, &QAction::triggered, this, [] { ThemeManager::instance().setMode(ThemeManager::Mode::Dark); });
    connect(m_themeSystemAction, &QAction::triggered, this, [] { ThemeManager::instance().setMode(ThemeManager::Mode::System); });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, syncThemeChecks);

    auto *test = menuBar()->addMenu(tr("&Prova"));
    m_slowAction = test->addAction(tr("Simula compilazione lenta (+1,5 s)"));
    m_slowAction->setCheckable(true);
    connect(m_slowAction, &QAction::toggled, this, [this](bool on) { m_preview->setSimulatedDelayMs(on ? 1500 : 0); });
    test->addAction(tr("Apri il log delle durate"), this, [this] {
        QMessageBox::information(this, tr("Log delle durate"),
                                 tr("Le durate sono registrate in formato JSON Lines in:\n%1\n\n"
                                    "Riepilogo: python3 tools/summarize_timings.py %1")
                                     .arg(TimingLog::instance().path()));
    });
}

void MainWindow::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_pdfHeader->setStyleSheet(QStringLiteral("background: %1; border-bottom: 1px solid %2;")
                                   .arg(p.surfaceBg.name(), p.border.name()));
    if (m_diffHeader)
        m_diffHeader->setStyleSheet(QStringLiteral("background: %1; border-bottom: 1px solid %2;")
                                        .arg(p.surfaceBg.name(), p.border.name()));
    m_pdfInfo->setStyleSheet(QStringLiteral("color: %1;").arg(p.fgMuted.name()));
    if (m_errorLabel && !m_errorLabel->text().isEmpty()) {
        const QColor ec = m_errorIsWarning ? p.warningFg : p.errorFg;
        m_errorLabel->setStyleSheet(QStringLiteral("color: %1;").arg(ec.name()));
    }
    m_trustBar->setStyleSheet(QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3;")
                                  .arg(p.infoBannerBg.name(), p.infoBannerFg.name(), p.infoBannerBorder.name()));
    m_conflictBar->setStyleSheet(QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3;")
                                     .arg(p.infoBannerBg.name(), p.infoBannerFg.name(), p.infoBannerBorder.name()));
    m_toolWarningBar->setStyleSheet(QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3;")
                                        .arg(p.surfaceBg.name(), p.fg.name(), p.border.name()));
    if (m_langProposalBar)
        m_langProposalBar->setStyleSheet(QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3;")
                                             .arg(p.surfaceBg.name(), p.fg.name(), p.border.name()));
    if (m_encodingBar)
        m_encodingBar->setStyleSheet(QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3;")
                                         .arg(p.infoBannerBg.name(), p.infoBannerFg.name(), p.infoBannerBorder.name()));
    m_pdf->applyTheme();
    if (m_bottomPanel)
        m_bottomPanel->applyTheme();
    if (m_gitPanel)
        m_gitPanel->applyTheme();
    if (m_gitDiffView)
        m_gitDiffView->applyTheme();
    for (EditorTab *t : m_tabList)
        if (t->editor)
            t->editor->applyTheme();
    refreshStatus();
}

void MainWindow::updateProjectMenu()
{
    auto populate = [this](QMenu *menu, bool includeProjectActions) {
        menu->clear();
        if (includeProjectActions) {
            menu->addAction(tr("Apri cartella…"), this, [this] {
                const QString d = QFileDialog::getExistingDirectory(this, tr("Apri cartella progetto"),
                                                                    m_projectDir.isEmpty() ? QDir::currentPath() : m_projectDir);
                if (!d.isEmpty())
                    openFolder(d);
            });
            menu->addAction(tr("Apri file…"), this, [this] {
                const QString p = QFileDialog::getOpenFileName(this, tr("Apri file"),
                                                               m_projectDir.isEmpty() ? QDir::currentPath() : m_projectDir);
                if (!p.isEmpty())
                    openFile(p);
            });
            menu->addSeparator();
        }
        const QStringList recents = SessionManager::recentProjects();
        if (recents.isEmpty()) {
            menu->addAction(tr("Nessun progetto recente"))->setEnabled(false);
        } else {
            for (const QString &r : recents) {
                menu->addAction(QDir(r).dirName() + QStringLiteral("  (") + r + ')', this, [this, r] { openFolder(r); });
            }
        }
        if (includeProjectActions && !m_projectDir.isEmpty()) {
            menu->addSeparator();
            menu->addAction(tr("Chiudi cartella"), this, [this] {
                if (m_runner && m_runner->isRunning())
                    m_runner->stop();
                if (m_lsp)
                    m_lsp->shutdownAll();
                flushDraftAutosave();
                persistSession();
                m_project->closeProject();
                m_projectDir.clear();
                m_trusted = false;
                m_trustBar->hide();
                m_preview->setProject({}, {});
                m_preview->setEnabled(false);
                m_explorer->setRootPath({});
                m_searchPanel->setRootPath({});
                m_gitPanel->setProjectContext(0, {}, false);
                LanguageRegistry::instance().reloadUserProfiles({});
                setSidebarVisible(false);
                updateTopBar();
                updateProjectMenu();
            });
        }
    };
    populate(m_projectMenu, true);
    if (m_recentProjectsMenu)
        populate(m_recentProjectsMenu, false);
}

void MainWindow::openFolder(const QString &dirPath, bool trusted)
{
    if (dirPath.isEmpty())
        return;
    const QString canonDir = ProjectContext::canonicalizeDir(dirPath);
    if (!QFileInfo::exists(canonDir) || !QFileInfo(canonDir).isDir())
        return;

    const ProjectId prevProjectId = m_project->id();
    const bool switchingProject = (!m_project->isScratch() && m_project->canonicalRoot() != canonDir);
    if (switchingProject) {
        if (m_runner && m_runner->isRunning())
            m_runner->stop();
        if (m_lsp)
            m_lsp->shutdownAll();
        flushDraftAutosave();
        persistSession();
        // #25: chiudi le schede pulite del vecchio progetto; eventuali schede sporche restano
        // legate al vecchio ownerProjectId/ownerProjectDir così non contaminano il nuovo progetto!
        for (int i = m_tabs->count() - 1; i >= 0; --i) {
            EditorTab *t = tabAt(i);
            if (t && t->ownerProjectId == prevProjectId && t->editor && !t->editor->isModified()) {
                if (!t->filePath.isEmpty())
                    unwatchFile(t->filePath);
                m_mruOrder.removeAll(t);
                m_tabList.removeOne(t);
                m_tabs->removeTab(i);
                delete t->editor;
                delete t;
            }
        }
        if (m_tabs->count() == 0)
            newUntitledTab(QStringLiteral("text"));
    }

    const ProjectIdentity pid = m_project->openProject(canonDir, trusted);
    m_projectDir = pid.canonicalRoot;
    m_trusted = pid.isTrusted();
    m_autoClosedSidebarForLatex = false;
    SessionManager::addRecentProject(m_projectDir);
    SessionManager::setLastProjectDir(m_projectDir);

    m_preview->setEnabled(m_trusted);
    m_trustBar->setVisible(!m_trusted);

    m_explorer->setRootPath(m_projectDir);
    m_searchPanel->setRootPath(m_projectDir);
    m_bottomPanel->setProjectDir(m_projectDir);
    // #4: passa lo stato di fiducia esplicito a GitPanel/GitClient (se non attendibile, MAI lanciare git!)
    m_gitPanel->setProjectContext(pid.id, m_projectDir, m_trusted);
    setSidebarVisible(true);
    showSidebarView(SidebarView::Files);

    // Carica profili JSON opzionali del progetto solo se attendibile (spec §7)
    LanguageRegistry::instance().reloadUserProfiles(m_trusted ? (m_projectDir + QStringLiteral("/.lesto/languages")) : QString());
    refreshCMakeTargetsAsync();

    // Ripristina la sessione del progetto (schede, cursori, cartelle espanse, vista)
    const ProjectSessionState st = SessionManager::loadProjectSession(m_projectDir);
    if (!st.expandedFolders.isEmpty())
        m_explorer->restoreExpandedPaths(st.expandedFolders);

    // Rimuove la scheda vuota iniziale se ci sono schede salvate
    if (!st.tabs.isEmpty()) {
        for (const TabSessionState &ts : st.tabs) {
            if (!ts.filePath.isEmpty() && QFileInfo::exists(ts.filePath)) {
                openFile(ts.filePath, m_trusted, ts.isPreview, ts.cursorLine + 1, ts.cursorCol);
                if (EditorTab *t = activeTab(); t && !ts.languageId.isEmpty())
                    setActiveTabLanguage(ts.languageId);
            }
        }
        if (st.activeTabIndex >= 0 && st.activeTabIndex < m_tabs->count())
            m_tabs->setCurrentIndex(st.activeTabIndex);
    }
    setSidebarVisible(st.sidebarVisible);
    setViewMode(ViewMode(st.viewMode));

    // Recupera eventuali bozze non salvate di istanze terminate in modo anomalo per questo progetto!
    recoverDraftsIfAny(m_projectDir);

    updateTopBar();
    updateProjectMenu();
    emit projectOpened(m_projectDir);
}

LatexEditor *MainWindow::newUntitledTab(const QString &langId, bool insertTemplate)
{
    auto *tab = new EditorTab;
    tab->draftId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    tab->ownerProjectId = m_project ? m_project->id() : 0;
    tab->ownerProjectDir = m_project ? m_project->canonicalRoot() : QString();
    tab->languageId = langId.isEmpty() ? QStringLiteral("text") : langId;
    tab->userChoseLanguage = (!langId.isEmpty() && langId != QLatin1String("text"));
    tab->loaded = true;
    tab->loadState = LoadState::Ready;
    tab->editor = new LatexEditor;
    tab->editor->setLanguage(tab->languageId);

    if (insertTemplate) {
        if (const LanguageProfile *p = LanguageRegistry::instance().findById(tab->languageId)) {
            if (!p->templateCode.isEmpty()) {
                tab->editor->setText(p->templateCode);
                tab->editor->setModified(true);
            }
        }
    }

    wireEditorSignals(tab);

    const int insertPos = m_tabs->currentIndex() >= 0 ? m_tabs->currentIndex() + 1 : m_tabs->count();
    m_tabList.insert(insertPos, tab);
    const int idx = m_tabs->insertTab(insertPos, tab->editor, tr("Senza nome %1").arg(++m_untitledCounter));
    updateTabTitle(idx);
    m_tabs->setCurrentIndex(idx);
    tab->editor->setFocus();
    scheduleSessionPersist();
    return tab->editor;
}

int MainWindow::findTabByPath(const QString &absPath) const
{
    const QFileInfo qfi(absPath);
    const QString canon = qfi.canonicalFilePath();
    const QString abs = qfi.absoluteFilePath();
    for (int i = 0; i < m_tabs->count(); ++i) {
        const EditorTab *t = tabForWidget(m_tabs->widget(i));
        if (!t || t->filePath.isEmpty())
            continue;
        if (t->filePath == abs)
            return i;
        if (!canon.isEmpty() && QFileInfo(t->filePath).canonicalFilePath() == canon)
            return i;
    }
    return -1;
}

int MainWindow::findPreviewTab() const
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        const EditorTab *t = tabForWidget(m_tabs->widget(i));
        if (t && t->isPreview)
            return i;
    }
    return -1;
}

EditorTab *MainWindow::tabForWidget(const QWidget *w) const
{
    if (!w)
        return nullptr;
    for (EditorTab *t : m_tabList) {
        if (t && t->editor == w)
            return t;
    }
    return nullptr;
}

int MainWindow::visualIndexOfTab(const EditorTab *t) const
{
    if (!t || !t->editor || !m_tabs)
        return -1;
    return m_tabs->indexOf(t->editor);
}

void MainWindow::updateEncodingBarForTab(EditorTab *tab)
{
    if (!m_encodingBar)
        return;
    if (!tab) {
        m_encodingBar->hide();
        return;
    }
    if (tab->loadState == LoadState::LoadFailed) {
        m_encodingLabel->setText(
            tr("Impossibile aprire «%1»: %2 (scheda in sola lettura).")
                .arg(QFileInfo(tab->filePath).fileName(), tab->loadError));
        m_reopenWin1252Btn->hide();
        m_reopenLatin1Btn->hide();
        m_encodingBar->show();
    } else if (tab->decodeLossy) {
        m_encodingLabel->setText(
            tr("«%1» contiene byte non UTF-8: aperto in sola lettura per evitare corruzione.")
                .arg(QFileInfo(tab->filePath).fileName()));
        m_reopenWin1252Btn->show();
        m_reopenLatin1Btn->show();
        m_encodingBar->show();
    } else {
        m_encodingBar->hide();
    }
}

void MainWindow::openFile(const QString &path, bool trusted, bool preview, int targetLine, int targetCol)
{
    const QString absPath = QFileInfo(path).absoluteFilePath();
    const QFileInfo fi(absPath);

    // Se già aperto, seleziona la scheda (promuovendola se non è anteprima).
    const int existing = findTabByPath(absPath);
    if (existing >= 0) {
        if (!preview)
            promotePreviewTab(existing);
        m_tabs->setCurrentIndex(existing);
        if (EditorTab *et = tabAt(existing); et && et->editor) {
            if (targetLine > 0)
                et->editor->goToLine(targetLine, targetCol);
            else
                et->editor->setFocus();
        }
        emit fileOpened();
        return;
    }

    // Imposta cartella progetto se ancora vuota (compatibilità fase 0)
    if (m_project->isScratch()) {
        const ProjectIdentity pid = m_project->openProject(fi.absolutePath(), trusted);
        m_projectDir = pid.canonicalRoot;
        m_trusted = pid.isTrusted();
        m_preview->setEnabled(m_trusted);
        m_trustBar->setVisible(!m_trusted);
        m_explorer->setRootPath(m_projectDir);
        m_searchPanel->setRootPath(m_projectDir);
        m_bottomPanel->setProjectDir(m_projectDir);
        m_gitPanel->setProjectContext(pid.id, m_projectDir, m_trusted);
        updateProjectMenu();
    } else if (trusted && ProjectContext::isPathInsideDir(absPath, m_project->canonicalRoot())) {
        // #5: concedi fiducia al progetto corrente SOLO se il file richiesto appartiene al progetto stesso!
        setTrusted(true);
    }

    // Riutilizza la scheda vuota iniziale se è l'unica scheda non modificata,
    // oppure riutilizza la scheda di anteprima esistente se preview == true (spec §4).
    int reuseIdx = -1;
    if (m_tabs->count() == 1) {
        if (EditorTab *only = tabAt(0); only && only->filePath.isEmpty() && !only->editor->isModified() &&
            only->editor->length() == 0 && !only->hasRecoveredDraft) {
            reuseIdx = 0;
        }
    }
    if (reuseIdx < 0 && preview) {
        reuseIdx = findPreviewTab();
    }

    EditorTab *tab = nullptr;
    if (reuseIdx >= 0) {
        tab = tabAt(reuseIdx);
        if (!tab->filePath.isEmpty())
            unwatchFile(tab->filePath);
    } else {
        tab = new EditorTab;
        tab->draftId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        tab->editor = new LatexEditor;
        wireEditorSignals(tab);
        m_tabList.push_back(tab);
        m_tabs->addTab(tab->editor, fi.fileName());
    }

    tab->filePath = absPath;
    tab->isBuiltinSample = false;
    if (!m_project->isScratch() && ProjectContext::isPathInsideDir(absPath, m_project->canonicalRoot())) {
        tab->ownerProjectId = m_project->id();
        tab->ownerProjectDir = m_project->canonicalRoot();
    } else {
        tab->ownerProjectId = 0;
        tab->ownerProjectDir.clear();
    }
    tab->isPreview = preview;
    tab->loaded = false;
    tab->loadState = LoadState::Loading;
    ++tab->loadGen;
    tab->decodeLossy = false;
    tab->loadError.clear();
    tab->externalChanged = false;
    tab->hasRecoveredDraft = false;
    tab->editor->setReadOnly(true); // I2 (#3): sola lettura finché il caricamento non riesce
    const LanguageProfile *prof = LanguageRegistry::instance().detectForFile(absPath);
    tab->languageId = prof ? prof->id : QStringLiteral("text");
    tab->editor->setLanguage(tab->languageId);
    LanguageRegistry::instance().recordUsed(tab->languageId);

    updateTabTitle(visualIndexOfTab(tab));
    m_tabs->setCurrentIndex(visualIndexOfTab(tab));
    updateTopBar();
    updateLatexVisibilityForCurrentTab();
    updateEncodingBarForTab(tab);

    // Ripristina la modalità vista per progetto LaTeX
    if (tab->editor->isLatex()) {
        QSettings settings;
        const QString viewKey = "view/" + QString::fromUtf8(fi.absolutePath().toUtf8().toBase64());
        setViewMode(ViewMode(settings.value(viewKey, int(ViewMode::Split)).toInt()));
        configureLatexProjectForTab(tab, true);
    }

    // Lettura asincrona con DiskVersion, decodifica stretta UTF-8/BOM/EOL e rilevamento linguaggio (spec §7, #1/#3/#8)
    struct FileLoadOut {
        bool readOk = false;
        QString readError;
        DiskVersion disk;
        DecodedText decoded;
        QString detectedLangId;
        IndentStyle indentStyle;
    };
    const QString projSnapshot = m_projectDir;
    const quint64 gen = tab->loadGen;
    auto *watcher = new QFutureWatcher<FileLoadOut>(this);
    QPointer<LatexEditor> edGuard(tab->editor);
    connect(watcher, &QFutureWatcher<FileLoadOut>::finished, this,
            [this, watcher, tab, edGuard, absPath, gen, targetLine, targetCol] {
        watcher->deleteLater();
        if (!edGuard || !m_tabList.contains(tab) || tab->filePath != absPath || tab->loadGen != gen)
            return;
        const FileLoadOut out = watcher->result();

        if (!out.readOk) {
            // I2 (#3): lettura fallita -> LoadFailed + readOnly, MAI documento vuoto salvabile!
            if (!tab->hasRecoveredDraft) {
                tab->loadState = LoadState::LoadFailed;
                tab->loaded = false;
                tab->loadError = out.readError;
                tab->editor->setReadOnly(true);
                if (tab == activeTab())
                    updateEncodingBarForTab(tab);
                statusBar()->showMessage(out.readError, 6000);
            }
            return;
        }

        tab->diskVersion = out.disk;
        tab->diskSnapshot = out.disk.rawBytes;
        tab->diskMtime = QFileInfo(absPath).lastModified();
        tab->encoding = out.decoded.encoding;
        tab->hasBom = out.decoded.hasBom;
        tab->eol = out.decoded.eol;
        tab->decodeLossy = out.decoded.lossy;

        if (!out.detectedLangId.isEmpty() && out.detectedLangId != tab->languageId && !tab->userChoseLanguage) {
            tab->languageId = out.detectedLangId;
            tab->editor->setLanguage(tab->languageId);
            LanguageRegistry::instance().recordUsed(tab->languageId);
            if (tab == activeTab()) {
                updateTopBar();
                updateLatexVisibilityForCurrentTab();
            }
        }
        tab->editor->setIndentStyle(out.indentStyle);

        // I3 (#1): se una bozza è già stata recuperata per questo file, NON sovrascriverla mai col disco!
        if (tab->hasRecoveredDraft) {
            watchFile(absPath);
            if (tab == activeTab())
                updateEncodingBarForTab(tab);
            updateTabTitle(visualIndexOfTab(tab));
            emit fileOpened();
            return;
        }

        auto toDisplayEol = [](const QString &s, EolStyle eol) -> QString {
            if (eol == EolStyle::Mixed)
                return s;
            QString r;
            r.reserve(s.size());
            for (int i = 0; i < s.size(); ++i) {
                if (s.at(i) == '\r') {
                    if (i + 1 < s.size() && s.at(i + 1) == '\n')
                        ++i;
                    r.append('\n');
                } else {
                    r.append(s.at(i));
                }
            }
            return r;
        };

        if (out.decoded.lossy) {
            // I4 (#8): byte non UTF-8 validi -> mantiene readOnly e propone riapertura in Windows-1252 / ISO-8859-1!
            tab->loadState = LoadState::Ready;
            tab->loaded = true;
            tab->editor->setText(toDisplayEol(out.decoded.text, out.decoded.eol));
            tab->editor->setModified(false);
            tab->editor->setReadOnly(true);
            watchFile(absPath);
            if (tab == activeTab())
                updateEncodingBarForTab(tab);
            updateTabTitle(visualIndexOfTab(tab));
            emit fileOpened();
            return;
        }

        tab->editor->setReadOnly(false);
        tab->editor->setText(toDisplayEol(out.decoded.text, out.decoded.eol));
        tab->editor->setModified(false);
        if (targetLine > 0)
            tab->editor->goToLine(targetLine, targetCol);
        else
            tab->editor->setCursorPosition(0, 0);
        tab->loadState = LoadState::Ready;
        tab->loaded = true;
        watchFile(absPath);

        if (tab == activeTab()) {
            updateEncodingBarForTab(tab);
            if (tab->editor->isLatex()) {
                configureLatexProjectForTab(tab, false);
                loadBibKeysForTab(tab);
                m_preview->notifyEdit(tab->editor->revision());
                m_preview->requestDraftNow();
            }
        }
        ensureLspForTab(tab);
        updateTabTitle(visualIndexOfTab(tab));
        scheduleSessionPersist();
        emit fileOpened();
    });
    watcher->setFuture(QtConcurrent::run([absPath, projSnapshot]() -> FileLoadOut {
        FileLoadOut out;
        out.readOk = DiskVersion::readFromFile(absPath, out.disk, &out.readError);
        if (!out.readOk)
            return out;
        out.decoded = DocumentController::decodeBytes(out.disk.rawBytes);
        out.detectedLangId = LanguageDetector::detectForFile(absPath, out.disk.rawBytes, projSnapshot);
        const LanguageProfile *p = LanguageRegistry::instance().findById(out.detectedLangId);
        out.indentStyle = LanguageDetector::detectIndentStyle(absPath, out.disk.rawBytes, p);
        return out;
    }));
}

void MainWindow::promotePreviewTab(int index)
{
    EditorTab *t = tabAt(index);
    if (!t)
        return;
    if (t->isPreview) {
        t->isPreview = false;
        updateTabTitle(index);
    }
}

void MainWindow::updateTabTitle(int index)
{
    EditorTab *t = tabAt(index);
    if (!t)
        return;
    QString title = t->filePath.isEmpty() ? m_tabs->tabText(index) : QFileInfo(t->filePath).fileName();
    title.remove(QStringLiteral(" ●"));
    if (title.startsWith(QStringLiteral("◦ ")))
        title = title.mid(2);
    if (t->filePath.isEmpty() && title.isEmpty())
        title = tr("Senza nome");
    if (t->editor && t->editor->isModified())
        title += QStringLiteral(" ●");
    if (t->isPreview)
        title.prepend(QStringLiteral("◦ "));
    m_tabs->setTabText(index, title);
    m_tabs->setTabToolTip(index, t->filePath.isEmpty() ? title : t->filePath);
}

void MainWindow::recordMruTab(EditorTab *tab)
{
    if (!tab)
        return;
    m_mruOrder.removeAll(tab);
    m_mruOrder.prepend(tab);
}

void MainWindow::switchTabMru(bool reverse)
{
    if (m_tabs->count() < 2)
        return;
    EditorTab *cur = activeTab();
    // Pulisce puntatori obsoleti
    QVector<EditorTab *> valid;
    for (EditorTab *t : m_mruOrder)
        if (m_tabList.contains(t))
            valid.push_back(t);
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (EditorTab *t = tabAt(i); t && !valid.contains(t))
            valid.push_back(t);
    }
    m_mruOrder = valid;

    int idx = m_mruOrder.indexOf(cur);
    if (idx < 0)
        idx = 0;
    const int nextMru = reverse ? (idx - 1 + m_mruOrder.size()) % m_mruOrder.size()
                                : (idx + 1) % m_mruOrder.size();
    const int tabIdx = visualIndexOfTab(m_mruOrder[nextMru]);
    if (tabIdx >= 0)
        m_tabs->setCurrentIndex(tabIdx);
}

void MainWindow::onCurrentTabChanged(int index)
{
    EditorTab *tab = tabAt(index);
    if (!tab)
        return;
    recordMruTab(tab);

    // Aggiorna banner conflitto disco, codifica/errore caricamento e proposta linguaggio
    if (tab->externalChanged)
        showExternalChangeBanner(tab);
    else
        m_conflictBar->hide();
    updateEncodingBarForTab(tab);
    if (m_langProposalBar) {
        if (!tab->proposedLanguageId.isEmpty() && !tab->userChoseLanguage && !tab->proposalDismissed) {
            if (const LanguageProfile *pp = LanguageRegistry::instance().findById(tab->proposedLanguageId)) {
                m_langProposalAcceptBtn->setText(tr("Passa a %1").arg(pp->label));
                m_langProposalBar->show();
            } else {
                m_langProposalBar->hide();
            }
        } else {
            m_langProposalBar->hide();
        }
    }

    // Aggiorna finestra, barra superiore e split PDF
    const QString name = tab->filePath.isEmpty() ? m_tabs->tabText(index) : QFileInfo(tab->filePath).fileName();
    setWindowTitle(tr("%1 — Lesto").arg(name));
    // #5: fiducia effettiva dell'anteprima (l'esempio incorporato è compilabile senza promuovere il progetto!)
    m_preview->setEnabled(tab->isBuiltinSample || m_trusted);
    m_trustBar->setVisible(!m_project->isScratch() && !m_trusted && !tab->isBuiltinSample);
    updateTopBar();
    updateLatexVisibilityForCurrentTab();

    if (tab->editor->isLatex() && tab->loaded) {
        configureLatexProjectForTab(tab, false);
        loadBibKeysForTab(tab);
        m_preview->notifyEdit(tab->editor->revision());
        m_preview->requestDraftNow();
    }
    if (tab->loaded)
        ensureLspForTab(tab);
    scheduleSessionPersist();
    refreshStatus();
}

void MainWindow::updateLatexVisibilityForCurrentTab()
{
    EditorTab *t = activeTab();
    const bool isLatex = t && t->editor && t->editor->isLatex();
    if (isLatex) {
        // Alla prima entrata in split LaTeX chiude automaticamente la barra laterale (spec §2)
        if (!m_autoClosedSidebarForLatex && sidebarVisible()) {
            m_autoClosedSidebarForLatex = true;
            setSidebarVisible(false);
        }
        m_tabs->setVisible(m_viewMode != ViewMode::PdfOnly);
        m_pdfPane->setVisible(m_viewMode != ViewMode::SourceOnly);
        enforceSmallScreenRule();
    } else {
        m_tabs->setVisible(true);
        m_pdfPane->setVisible(false);
        m_errorLabel->clear();
    }
    m_logButton->setVisible(isLatex);
    if (!isLatex)
        m_logView->hide();
}

void MainWindow::enforceSmallScreenRule()
{
    // Regola per gli schermi piccoli (spec §2):
    // se una metà diventa più stretta di 440 pixel logici, richiude prima la barra laterale.
    if (!m_pdfPane->isVisible() || !m_tabs->isVisible())
        return;
    const int availWorkWidth = m_workSplit->width();
    const bool halfTooNarrow = (availWorkWidth < 2 * kMinSplitHalfPx) ||
                               (m_tabs->width() > 0 && m_tabs->width() < kMinSplitHalfPx) ||
                               (m_pdfPane->width() > 0 && m_pdfPane->width() < kMinSplitHalfPx);
    if (sidebarVisible() && halfTooNarrow) {
        setSidebarVisible(false);
    }
}

void MainWindow::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    enforceSmallScreenRule();
}

void MainWindow::updateTopBar()
{
    m_projectBtn->setText((m_projectDir.isEmpty() ? tr("Nessun progetto") : QDir(m_projectDir).dirName()) +
                          QStringLiteral(" ▾"));
    EditorTab *t = activeTab();
    const QString langId = t ? t->languageId : QStringLiteral("text");
    const LanguageProfile *p = LanguageRegistry::instance().findById(langId);
    const QString label = p ? p->label : tr("Testo semplice");
    m_langBtn->setText(label + QStringLiteral(" ▾"));

    const bool isLatex = p && p->isLatex;
    m_runAction->setText(isLatex ? tr("Compila") : tr("Esegui"));
    m_runAction->setToolTip(isLatex ? tr("Compilazione completa con latexmk (F5)")
                                    : tr("Compila ed esegui in %1 (F5)").arg(label));

    // Controlla strumenti mancanti (spec §3)
    const ToolStatus st = LanguageRegistry::instance().checkToolStatus(langId);
    if (!st.summaryMessage.isEmpty() && langId != QLatin1String("text")) {
        m_toolWarningLabel->setText(st.summaryMessage);
        m_toolWarningBar->show();
    } else {
        m_toolWarningBar->hide();
    }
}

void MainWindow::setActiveTabLanguage(const QString &langId)
{
    EditorTab *t = activeTab();
    if (!t || !t->editor)
        return;
    t->languageId = langId;
    t->userChoseLanguage = true;
    t->proposedLanguageId.clear();
    if (m_langProposalBar)
        m_langProposalBar->hide();
    t->editor->setLanguage(langId);
    LanguageRegistry::instance().recordUsed(langId);
    updateTopBar();
    updateLatexVisibilityForCurrentTab();
    if (t->editor->isLatex()) {
        if (!t->filePath.isEmpty()) {
            const QFileInfo fi(t->filePath);
            m_preview->setProject(fi.absolutePath(), fi.fileName());
        } else {
            const QString scratchDir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/lesto/scratch");
            QDir().mkpath(scratchDir);
            m_preview->setProject(scratchDir, t->draftId + QStringLiteral(".tex"));
        }
        m_preview->notifyEdit(t->editor->revision());
        m_preview->requestDraftNow();
    }
    emit tabLanguageChanged(langId);
}

void MainWindow::onEditorRevisionChanged(EditorTab *tab, quint64 rev)
{
    if (!tab || !tab->loaded)
        return;
    const int idx = visualIndexOfTab(tab);
    if (idx >= 0) {
        promotePreviewTab(idx); // digitare promuove la scheda di anteprima a permanente (spec §4)
        updateTabTitle(idx);
    }
    scheduleDraftAutosave();
    if (tab == activeTab()) {
        if (tab->editor->isLatex()) {
            ++m_latexGlobalRev;
            m_preview->notifyEdit(rev);
            updateSyncTexStaleIndicator();
            refreshStatus();
        }
        if (!tab->filePath.isEmpty()) {
            m_lspChangeTimer.start();
        } else if (!tab->userChoseLanguage && !tab->proposalDismissed && tab->languageId == QLatin1String("text") &&
                   m_langProposalBar) {
            const LanguageProposal prop = LanguageDetector::proposeFromContent(tab->editor->utf8Text().left(8192));
            if (!prop.languageId.isEmpty() && prop.languageId != tab->languageId) {
                if (const LanguageProfile *pp = LanguageRegistry::instance().findById(prop.languageId)) {
                    tab->proposedLanguageId = prop.languageId;
                    m_langProposalLabel->setText(
                        tr("Questo foglio sembra %1 (%2). Vuoi attivare questa modalità?").arg(pp->label, prop.reason));
                    m_langProposalAcceptBtn->setText(tr("Passa a %1").arg(pp->label));
                    m_langProposalBar->show();
                }
            } else if (prop.languageId.isEmpty()) {
                tab->proposedLanguageId.clear();
                m_langProposalBar->hide();
            }
        }
    }
}

void MainWindow::closeTab(int index)
{
    EditorTab *t = tabAt(index);
    if (!t)
        return;
    if (t->editor && t->editor->isModified()) {
        const QString name = t->filePath.isEmpty() ? m_tabs->tabText(index) : QFileInfo(t->filePath).fileName();
        const auto ans = ItalianDialogs::askSaveDiscardCancel(
            this, tr("Modifiche non salvate"), tr("Salvare le modifiche a %1?").arg(name));
        if (ans == ItalianDialogs::SaveChoice::Cancel)
            return;
        if (ans == ItalianDialogs::SaveChoice::Save && !saveTab(visualIndexOfTab(t), false))
            return;
    }
    if (!t->filePath.isEmpty()) {
        unwatchFile(t->filePath);
        const QString rootDir = m_projectDir.isEmpty() ? QFileInfo(t->filePath).absolutePath() : m_projectDir;
        if (LspClient *c = m_lsp->existingClientFor(t->languageId, rootDir))
            c->didClose(t->filePath);
    }
    SessionManager::removeDraft(m_instanceId, t->draftId);
    m_mruOrder.removeAll(t);
    const int vis = visualIndexOfTab(t);
    m_tabList.removeOne(t);
    if (vis >= 0)
        m_tabs->removeTab(vis);
    delete t->editor;
    delete t;

    if (m_tabs->count() == 0)
        newUntitledTab(QStringLiteral("text"));
    scheduleSessionPersist();
}

bool MainWindow::reopenTabWithEncoding(int index, TextEncoding enc)
{
    EditorTab *t = tabAt(index);
    if (!t || t->filePath.isEmpty())
        return false;
    DiskVersion disk;
    QString err;
    if (!DiskVersion::readFromFile(t->filePath, disk, &err)) {
        statusBar()->showMessage(err, 5000);
        return false;
    }
    const DecodedText dec = DocumentController::decodeBytes(disk.rawBytes, enc);
    QString display = dec.text;
    if (dec.eol != EolStyle::Mixed) {
        display.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        display.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    }
    t->diskVersion = disk;
    t->diskSnapshot = disk.rawBytes;
    t->diskMtime = QFileInfo(t->filePath).lastModified();
    t->encoding = dec.encoding;
    t->hasBom = dec.hasBom;
    t->eol = dec.eol;
    t->decodeLossy = dec.lossy;
    t->loadState = LoadState::Ready;
    t->loaded = true;
    t->hasRecoveredDraft = false;
    t->externalChanged = false;
    t->editor->setReadOnly(dec.lossy);
    t->editor->setText(display);
    t->editor->setModified(false);
    updateEncodingBarForTab(t);
    updateTabTitle(visualIndexOfTab(t));
    return !dec.lossy;
}

DocumentController::SaveResult MainWindow::saveTabDirect(int index,
                                                         const QString &explicitTargetPath,
                                                         std::optional<DiskVersion> confirmedDiskOverwrite,
                                                         bool allowOverwriteNewPath)
{
    DocumentController::SaveResult res;
    EditorTab *t = tabAt(index);
    if (!t || !t->editor) {
        res.error = tr("Scheda non valida.");
        return res;
    }

    // I2 (#3): mai salvare un file in stato Loading o LoadFailed
    if (t->loadState != LoadState::Ready) {
        res.error = tr("Il file non è pronto per il salvataggio (caricamento non completato o non riuscito).");
        return res;
    }
    // I4 (#8): mai salvare byte decodificati con perdita (U+FFFD)
    if (t->decodeLossy) {
        res.needsEncodingChoice = true;
        res.error = tr("Il file contiene byte non UTF-8: riaprilo prima in Windows-1252 o ISO-8859-1.");
        return res;
    }

    QString targetPath = explicitTargetPath.isEmpty()
                             ? t->filePath
                             : DocumentController::appendDefaultExtensionIfMissing(explicitTargetPath, t->languageId);
    if (targetPath.isEmpty()) {
        res.error = tr("Percorso di salvataggio mancante.");
        return res;
    }
    const QString finalAbs = QFileInfo(targetPath).absoluteFilePath();
    res.finalTargetPath = finalAbs;

    // I6 (#2): Salva con nome / nuovo percorso su file già esistente richiede conferma sul percorso finale
    const bool isNewPath = (t->filePath.isEmpty() || finalAbs != t->filePath);
    if (isNewPath && QFileInfo::exists(finalAbs) && !allowOverwriteNewPath) {
        res.needsOverwriteConfirm = true;
        return res;
    }

    // I5 (#11): verifica DiskVersion esatta (SHA-256 + stat) prima di sovrascrivere un file aperto
    if (!isNewPath && QFileInfo::exists(finalAbs)) {
        DiskVersion curDisk;
        if (DiskVersion::readFromFile(finalAbs, curDisk)) {
            bool changed = false;
            if (t->diskVersion.valid())
                changed = !curDisk.sameContentAndStat(t->diskVersion);
            else if (!t->diskSnapshot.isEmpty())
                changed = (curDisk.rawBytes != t->diskSnapshot);
            else
                changed = t->externalChanged;

            if (changed) {
                const bool confirmedMatches =
                    confirmedDiskOverwrite.has_value() && curDisk.sameContentAndStat(*confirmedDiskOverwrite);
                if (!confirmedMatches) {
                    t->externalChanged = true;
                    res.needsConflictPrompt = true;
                    res.latestDisk = curDisk;
                    return res;
                }
            }
        }
    }

    // I4 (#8): ricodifica preservando codifica originale, BOM e stile di fine riga (LF/CRLF/CR)
    bool encLossy = false;
    const QByteArray bytes =
        DocumentController::encodeText(t->editor->text(), t->encoding, t->hasBom, t->eol, &encLossy);
    if (encLossy) {
        res.needsEncodingChoice = true;
        res.error = tr("Il testo contiene caratteri non rappresentabili in %1.")
                        .arg(DocumentController::encodingLabel(t->encoding, t->hasBom));
        return res;
    }

    unwatchFile(finalAbs);
    QSaveFile f(finalAbs); // scrittura atomica (spec §4)
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) < 0 || !f.commit()) {
        res.error = tr("Impossibile salvare %1").arg(finalAbs);
        watchFile(finalAbs);
        return res;
    }

    const bool pathChanged = (t->filePath != finalAbs);
    if (!t->filePath.isEmpty() && pathChanged)
        unwatchFile(t->filePath);
    t->filePath = finalAbs;
    DiskVersion newDisk;
    if (DiskVersion::readFromFile(finalAbs, newDisk))
        t->diskVersion = newDisk;
    t->diskSnapshot = bytes;
    t->diskMtime = QFileInfo(t->filePath).lastModified();
    t->externalChanged = false;
    t->hasRecoveredDraft = false;
    t->editor->setModified(false);
    watchFile(t->filePath);
    SessionManager::removeDraft(m_instanceId, t->draftId);

    if (t == activeTab()) {
        m_conflictBar->hide();
        updateEncodingBarForTab(t);
    }
    updateTabTitle(visualIndexOfTab(t));

    if (t == activeTab() && t->editor->isLatex()) {
        const QFileInfo fi(t->filePath);
        m_preview->setProject(fi.absolutePath(), fi.fileName());
        loadBibKeysForTab(t);
        m_preview->notifySaved();
    }
    if (!t->filePath.isEmpty()) {
        const QString rootDir = m_projectDir.isEmpty() ? QFileInfo(t->filePath).absolutePath() : m_projectDir;
        if (LspClient *c = m_lsp->existingClientFor(t->languageId, rootDir))
            c->didSave(t->filePath);
    }
    if (m_gitPanel)
        m_gitPanel->scheduleRefresh();

    res.ok = true;
    res.latestDisk = t->diskVersion;
    return res;
}

bool MainWindow::saveTab(int index, bool saveAs)
{
    EditorTab *t = tabAt(index);
    if (!t || !t->editor)
        return false;

    if (t->loadState != LoadState::Ready) {
        statusBar()->showMessage(tr("Impossibile salvare: caricamento del file non riuscito o ancora in corso."), 5000);
        return false;
    }
    if (t->decodeLossy) {
        updateEncodingBarForTab(t);
        statusBar()->showMessage(tr("File con byte non UTF-8: scegli una codifica nella barra superiore prima di salvare."), 5000);
        return false;
    }

    QString explicitPath;
    bool allowOverwrite = false;
    if (saveAs || t->filePath.isEmpty()) {
        const LanguageProfile *prof = LanguageRegistry::instance().findById(t->languageId);
        const QString defExt = (prof && !prof->defaultExtension.isEmpty()) ? prof->defaultExtension : QStringLiteral(".txt");
        const QString baseDir = !t->filePath.isEmpty() ? QFileInfo(t->filePath).absolutePath()
                                : (!m_projectDir.isEmpty() ? m_projectDir : QDir::currentPath());
        const QString suggested = QDir(baseDir).filePath(QStringLiteral("senza_nome") + defExt);
        const QString picked = QFileDialog::getSaveFileName(this, tr("Salva file"), suggested);
        if (picked.isEmpty())
            return false;
        explicitPath = DocumentController::appendDefaultExtensionIfMissing(picked, t->languageId);
        // I6 (#2): QFileDialog ha chiesto conferma solo su `picked`. Se aggiungendo l'estensione
        // il percorso finale coincide con un file già esistente, chiedi conferma esplicita!
        if (explicitPath != picked && QFileInfo::exists(explicitPath)) {
            if (!ItalianDialogs::askConfirm(
                    this, tr("Sovrascrivere il file?"),
                    tr("Il file «%1» esiste già. Vuoi sovrascriverlo?").arg(QFileInfo(explicitPath).fileName()),
                    tr("Sovrascrivi"))) {
                return false;
            }
        }
        allowOverwrite = true;
    }

    auto res = saveTabDirect(index, explicitPath, std::nullopt, allowOverwrite);
    if (res.needsConflictPrompt) {
        compareExternalChange(t);
        return false;
    }
    if (res.needsEncodingChoice) {
        if (ItalianDialogs::askConfirm(
                this, tr("Caratteri non rappresentabili"),
                res.error + QStringLiteral("\n") + tr("Vuoi salvare invece in UTF-8?"),
                tr("Salva in UTF-8"))) {
            t->encoding = TextEncoding::Utf8;
            t->hasBom = false;
            res = saveTabDirect(index, explicitPath, std::nullopt, allowOverwrite);
        } else {
            return false;
        }
    }
    if (!res.ok) {
        if (!res.error.isEmpty())
            QMessageBox::warning(this, tr("Salvataggio non riuscito"), res.error);
        return false;
    }
    return true;
}

void MainWindow::saveAll()
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        EditorTab *t = tabAt(i);
        if (t && t->editor && t->editor->isModified() && !t->filePath.isEmpty())
            saveTab(i, false);
    }
}

void MainWindow::watchFile(const QString &absPath)
{
    if (!absPath.isEmpty() && QFileInfo::exists(absPath) && !m_fileWatcher.files().contains(absPath))
        m_fileWatcher.addPath(absPath);
}

void MainWindow::unwatchFile(const QString &absPath)
{
    if (!absPath.isEmpty() && m_fileWatcher.files().contains(absPath))
        m_fileWatcher.removePath(absPath);
}

void MainWindow::onDiskFileChanged(const QString &path)
{
    const int idx = findTabByPath(path);
    EditorTab *t = tabAt(idx);
    if (!t)
        return;
    if (!QFileInfo::exists(path))
        return;
    // Ri-aggiunge il watch in caso di salvataggio atomico (rename) da editor esterno
    watchFile(path);

    DiskVersion curDisk;
    if (!DiskVersion::readFromFile(path, curDisk))
        return;
    if (t->diskVersion.valid() && curDisk.sameContentAndStat(t->diskVersion))
        return;
    if (!t->diskVersion.valid() && curDisk.rawBytes == t->diskSnapshot)
        return;

    if (!t->editor->isModified()) {
        // Nessuna modifica locale: ricarica pulitamente conservando codifica, EOL e cursore
        int line = 0, col = 0;
        t->editor->getCursorPosition(&line, &col);
        const auto forcedEnc = (t->encoding == TextEncoding::Windows1252 || t->encoding == TextEncoding::Latin1)
                                   ? std::optional<TextEncoding>(t->encoding)
                                   : std::nullopt;
        const DecodedText dec = DocumentController::decodeBytes(curDisk.rawBytes, forcedEnc);
        QString display = dec.text;
        if (dec.eol != EolStyle::Mixed) {
            display.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            display.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        }
        t->diskVersion = curDisk;
        t->diskSnapshot = curDisk.rawBytes;
        t->diskMtime = QFileInfo(path).lastModified();
        t->encoding = dec.encoding;
        t->hasBom = dec.hasBom;
        t->eol = dec.eol;
        t->decodeLossy = dec.lossy;
        t->editor->setReadOnly(dec.lossy);
        t->editor->setText(display);
        t->editor->setModified(false);
        t->editor->setCursorPosition(qMin(line, qMax(0, t->editor->lines() - 1)), col);
        if (t == activeTab())
            updateEncodingBarForTab(t);
        return;
    }

    t->externalChanged = true;
    if (t == activeTab())
        showExternalChangeBanner(t);
}

void MainWindow::showExternalChangeBanner(EditorTab *tab)
{
    m_conflictLabel->setText(tr("«%1» è cambiato sul disco mentre lo stai modificando.").arg(QFileInfo(tab->filePath).fileName()));
    m_conflictBar->show();
}

void MainWindow::compareExternalChange(EditorTab *tab)
{
    if (!tab || tab->filePath.isEmpty())
        return;
    // I5 (#11): cattura DiskVersion esatta prima di mostrare il diff;
    // se il file cambia di nuovo (B -> C) mentre il dialogo è aperto, la sovrascrittura viene respinta!
    DiskVersion shownDisk;
    const bool hasDisk = DiskVersion::readFromFile(tab->filePath, shownDisk);
    const auto forcedEnc = (tab->encoding == TextEncoding::Windows1252 || tab->encoding == TextEncoding::Latin1)
                               ? std::optional<TextEncoding>(tab->encoding)
                               : std::nullopt;
    const QString diskText = hasDisk ? DocumentController::decodeBytes(shownDisk.rawBytes, forcedEnc).text : QString();
    const QString bufText = tab->editor->text();

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Confronto modifiche — %1").arg(QFileInfo(tab->filePath).fileName()));
    dlg.resize(820, 560);
    auto *vl = new QVBoxLayout(&dlg);
    vl->addWidget(new QLabel(tr("Differenze tra la versione su disco (-) e la tua copia nell'editor (+):")));
    auto *diff = new DiffView;
    diff->setTextComparison(tr("Versione su disco"), diskText, tr("Tua bozza nell'editor"), bufText);
    vl->addWidget(diff, 1);

    auto *row = new QHBoxLayout;
    auto *reloadBtn = new QPushButton(tr("Ricarica dal disco"));
    auto *overwriteBtn = new QPushButton(tr("Sovrascrivi con la mia bozza"));
    overwriteBtn->setProperty("primary", true);
    auto *cancelBtn = new QPushButton(tr("Annulla"));
    row->addStretch();
    row->addWidget(reloadBtn);
    row->addWidget(overwriteBtn);
    row->addWidget(cancelBtn);
    vl->addLayout(row);

    int choice = 0;
    connect(reloadBtn, &QPushButton::clicked, &dlg, [&] { choice = 1; dlg.accept(); });
    connect(overwriteBtn, &QPushButton::clicked, &dlg, [&] { choice = 2; dlg.accept(); });
    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);

    if (dlg.exec() == QDialog::Accepted) {
        if (choice == 1) {
            reloadTabFromDisk(tab);
        } else if (choice == 2) {
            const auto res = saveTabDirect(visualIndexOfTab(tab), {},
                                           hasDisk ? std::optional<DiskVersion>(shownDisk) : std::nullopt,
                                           false);
            if (res.needsConflictPrompt) {
                statusBar()->showMessage(tr("Il file è cambiato di nuovo sul disco: confronta la nuova versione."), 5000);
                compareExternalChange(tab);
            } else if (!res.ok && !res.error.isEmpty()) {
                QMessageBox::warning(this, tr("Salvataggio non riuscito"), res.error);
            }
        }
    }
}

void MainWindow::reloadTabFromDisk(EditorTab *tab)
{
    if (!tab || tab->filePath.isEmpty())
        return;
    DiskVersion disk;
    if (!DiskVersion::readFromFile(tab->filePath, disk))
        return;
    const auto forcedEnc = (tab->encoding == TextEncoding::Windows1252 || tab->encoding == TextEncoding::Latin1)
                               ? std::optional<TextEncoding>(tab->encoding)
                               : std::nullopt;
    const DecodedText dec = DocumentController::decodeBytes(disk.rawBytes, forcedEnc);
    QString display = dec.text;
    if (dec.eol != EolStyle::Mixed) {
        display.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        display.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    }
    int line = 0, col = 0;
    tab->editor->getCursorPosition(&line, &col);
    tab->diskVersion = disk;
    tab->diskSnapshot = disk.rawBytes;
    tab->diskMtime = QFileInfo(tab->filePath).lastModified();
    tab->encoding = dec.encoding;
    tab->hasBom = dec.hasBom;
    tab->eol = dec.eol;
    tab->decodeLossy = dec.lossy;
    tab->loadState = LoadState::Ready;
    tab->loaded = true;
    tab->hasRecoveredDraft = false;
    tab->externalChanged = false;
    tab->editor->setReadOnly(dec.lossy);
    tab->editor->setText(display);
    tab->editor->setModified(false);
    tab->editor->setCursorPosition(qMin(line, qMax(0, tab->editor->lines() - 1)), col);
    SessionManager::removeDraft(m_instanceId, tab->draftId);
    updateTabTitle(visualIndexOfTab(tab));
    if (tab == activeTab()) {
        m_conflictBar->hide();
        updateEncodingBarForTab(tab);
    }
}

void MainWindow::onPathRenamed(const QString &oldPath, const QString &newPath)
{
    const QString oldNorm = QFileInfo(oldPath).absoluteFilePath();
    const QString newNorm = QFileInfo(newPath).absoluteFilePath();
    bool anyRenamed = false;
    for (int i = 0; i < m_tabs->count(); ++i) {
        EditorTab *t = tabAt(i);
        if (!t || t->filePath.isEmpty())
            continue;
        QString updated;
        if (t->filePath == oldNorm)
            updated = newNorm;
        else if (t->filePath.startsWith(oldNorm + '/'))
            updated = newNorm + t->filePath.mid(oldNorm.size());
        if (updated.isEmpty())
            continue;

        const QString prevPath = t->filePath;
        const QString rootDir = m_projectDir.isEmpty() ? QFileInfo(prevPath).absolutePath() : m_projectDir;
        if (LspClient *c = m_lsp->existingClientFor(t->languageId, rootDir))
            c->didClose(prevPath);

        unwatchFile(prevPath);
        t->filePath = updated;
        watchFile(t->filePath);
        updateTabTitle(i);
        ensureLspForTab(t);

        // #13: aggiorna immediatamente metadati della bozza su disco se la scheda è sporca
        if (t->editor && t->editor->isModified()) {
            int line = 0, col = 0;
            t->editor->getCursorPosition(&line, &col);
            RecoveredDraft d;
            d.instanceId = m_instanceId;
            d.draftId = t->draftId;
            d.projectDir = t->ownerProjectDir;
            d.filePath = t->filePath;
            d.languageId = t->languageId;
            d.content = t->editor->utf8Text();
            d.cursorLine = line;
            d.cursorCol = col;
            SessionManager::saveDraft(d);
        }
        anyRenamed = true;
    }
    if (anyRenamed)
        persistSession();
}

void MainWindow::onPathDeleted(const QString &absPath)
{
    const QString norm = QFileInfo(absPath).absoluteFilePath();
    for (EditorTab *t : m_tabList) {
        if (t->filePath == norm || t->filePath.startsWith(norm + '/'))
            unwatchFile(t->filePath);
    }
}

void MainWindow::setSidebarVisible(bool visible)
{
    if (visible == m_sidebarContainer->isVisible())
        return;
    if (!visible && m_sidebarContainer->width() > 0)
        m_lastSidebarWidth = m_sidebarContainer->width();
    m_sidebarContainer->setVisible(visible);
    if (visible) {
        const int total = qMax(width(), 800);
        m_outerSplit->setSizes({qBound(190, m_lastSidebarWidth, 420), qMax(400, total - m_lastSidebarWidth)});
    }
    if (m_sidebarAction) {
        QSignalBlocker b(m_sidebarAction);
        m_sidebarAction->setChecked(visible);
    }
}

bool MainWindow::sidebarVisible() const
{
    return m_sidebarContainer->isVisible();
}

void MainWindow::showSidebarView(SidebarView view)
{
    setSidebarVisible(true);
    m_sidebarStack->setCurrentIndex(int(view));
    m_sbFilesBtn->setChecked(view == SidebarView::Files);
    m_sbSearchBtn->setChecked(view == SidebarView::Search);
    m_sbGitBtn->setChecked(view == SidebarView::Git);
    if (view == SidebarView::Search)
        m_searchPanel->focusSearchInput();
}

void MainWindow::openQuickOpen()
{
    if (m_projectDir.isEmpty())
        return;
    if (!m_quickOpen) {
        m_quickOpen = new QuickOpenDialog(this);
        connect(m_quickOpen, &QuickOpenDialog::fileChosen, this, [this](const QString &p) {
            openFile(p, m_trusted, false);
        });
    }
    const QPoint topCenter = mapToGlobal(QPoint((width() - m_quickOpen->width()) / 2, 56));
    m_quickOpen->move(topCenter);
    m_quickOpen->openForProject(m_projectDir);
}

void MainWindow::openLanguageSelector()
{
    if (!m_langPopup) {
        m_langPopup = new LanguageSelectorPopup(this);
        connect(m_langPopup, &LanguageSelectorPopup::languageSelected, this, &MainWindow::setActiveTabLanguage);
        connect(m_langPopup, &LanguageSelectorPopup::newScratchRequested, this, [this](const QString &langId) {
            newUntitledTab(langId, false);
        });
        connect(m_langPopup, &LanguageSelectorPopup::insertTemplateRequested, this, [this](const QString &langId) {
            EditorTab *t = activeTab();
            if (!t || !t->editor)
                return;
            if (const LanguageProfile *p = LanguageRegistry::instance().findById(langId)) {
                if (!p->templateCode.isEmpty())
                    t->editor->setText(p->templateCode);
            }
        });
        connect(m_langPopup, &LanguageSelectorPopup::latexEngineSelected, this, [this](const QString &eng) {
            m_preview->setEngineOverride(eng);
            if (EditorTab *t = activeTab(); t && t->editor->isLatex())
                m_preview->requestDraftNow();
        });
        connect(m_langPopup, &LanguageSelectorPopup::latexMainFileChooseRequested, this,
                &MainWindow::chooseLatexMainDocumentInteractive);
        connect(m_langPopup, &LanguageSelectorPopup::runTargetSelected, this, [this](const QString &target) {
            if (EditorTab *t = activeTab()) {
                t->runTarget = target;
                setSavedRunTargetFor(t->languageId, target);
                statusBar()->showMessage(tr("Bersaglio F5 impostato: %1").arg(target), 3000);
            }
        });
        connect(m_langPopup, &LanguageSelectorPopup::customRunCommandRequested, this, [this] {
            EditorTab *t = activeTab();
            if (!t)
                return;
            bool ok = false;
            const QString cur = customRunCommandFor(t->languageId);
            const QString cmd = QInputDialog::getText(
                this, tr("Comando F5 personalizzato"),
                tr("Comando da eseguire (variabili: {file}, {fileDir}, {projectDir}, {outBinary}; lascia vuoto per ripristinare):"),
                QLineEdit::Normal, cur, &ok);
            if (ok)
                setCustomRunCommandFor(t->languageId, cmd.trimmed());
        });
        connect(m_langPopup, &LanguageSelectorPopup::toolConfigured, this, [this](const QString &) { updateTopBar(); });
        connect(m_langPopup, &LanguageSelectorPopup::newJsonProfileRequested, this, &MainWindow::openNewJsonProfileDialog);
    }

    EditorTab *t = activeTab();
    LanguageSelectorContext ctx;
    ctx.currentLangId = t ? t->languageId : QStringLiteral("text");
    ctx.isEmptySheet = !t || !t->editor || t->editor->text().trimmed().isEmpty();
    ctx.isLatex = t && t->editor && t->editor->isLatex();
    ctx.latexMainFile = m_preview->mainRelPath();
    if (t && !ctx.isLatex) {
        if (t->languageId == QLatin1String("c") || t->languageId == QLatin1String("cpp")) {
            // Non blocca mai il thread grafico: usa i target già raccolti via CMake File API in background
            ctx.runTargets << QStringLiteral("File corrente");
            if (!m_projectDir.isEmpty()) {
                const auto parsed = RunController::parseCMakeFileApiTargets(RunController::cmakeBuildDirForProject(m_projectDir));
                if (!parsed.isEmpty()) {
                    for (const auto &ct : parsed)
                        ctx.runTargets << QStringLiteral("CMake: ") + ct.name;
                } else {
                    ctx.runTargets.append(m_cachedCmakeTargets);
                    refreshCMakeTargetsAsync();
                }
            }
        } else {
            ctx.runTargets = RunController::detectProjectTargets(m_projectDir, t->languageId);
        }
        ctx.selectedRunTarget = t->runTarget.isEmpty() ? savedRunTargetFor(t->languageId) : t->runTarget;
        if (ctx.selectedRunTarget.isEmpty() && !ctx.runTargets.isEmpty())
            ctx.selectedRunTarget = ctx.runTargets.first();
    }
    const QPoint pos = m_langBtn->mapToGlobal(QPoint(0, m_langBtn->height() + 2));
    m_langPopup->openAt(pos, ctx);
}

void MainWindow::openNewJsonProfileDialog()
{
    const QString dir = LanguageRegistry::instance().userProfilesDir();
    QDir().mkpath(dir);
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, tr("Nuovo profilo linguaggio JSON"),
        tr("Nome del profilo (es. zig, lua, ruby):"), QLineEdit::Normal, QStringLiteral("custom"), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    const QString id = name.trimmed().toLower().replace(' ', '_');
    const QString filePath = QDir(dir).filePath(id + QStringLiteral(".json"));
    if (!QFileInfo::exists(filePath)) {
        const QByteArray sample = QStringLiteral(
                                      "{\n"
                                      "  \"id\": \"%1\",\n"
                                      "  \"label\": \"%2\",\n"
                                      "  \"extensions\": [\".%1\"],\n"
                                      "  \"highlight\": \"%1\",\n"
                                      "  \"keywords\": [\"if\", \"else\", \"while\", \"return\"],\n"
                                      "  \"run\": [{\"program\": \"%1\", \"args\": [\"{file}\"], \"cwd\": \"{fileDir}\"}],\n"
                                      "  \"languageServer\": {\"program\": \"\", \"args\": []}\n"
                                      "}\n")
                                      .arg(id, name.trimmed())
                                      .toUtf8();
        QSaveFile f(filePath);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(sample);
            f.commit();
        }
    }
    LanguageRegistry::instance().reloadUserProfiles();
    // #5: aprire un profilo utente in ~/.config non deve mai concedere fiducia al progetto aperto!
    openFile(filePath, false, false);
}

void MainWindow::onRunOrCompile()
{
    EditorTab *t = activeTab();
    if (!t || !t->editor)
        return;
    if (t->editor->isLatex()) {
        if (!t->isBuiltinSample && !m_trusted && !m_project->isScratch()) {
            if (!ItalianDialogs::askConfirm(
                    this, tr("Abilita strumenti del progetto"),
                    tr("Questo progetto è aperto in sola modifica.\nAbilitare compilazione, esecuzione e server LSP per «%1»?")
                        .arg(QDir(m_projectDir).dirName()),
                    tr("Abilita")))
                return;
            setTrusted(true);
        }
        m_preview->requestFull();
        return;
    }

    // Sicurezza §7: se si esegue in un progetto non attendibile, chiedi conferma
    const bool inProject = !t->filePath.isEmpty() && !m_project->isScratch() &&
                           ProjectContext::isPathInsideDir(t->filePath, m_project->canonicalRoot());
    if (inProject && !m_trusted) {
        if (!ItalianDialogs::askConfirm(
                this, tr("Abilita strumenti del progetto"),
                tr("Questo progetto è aperto in sola modifica.\nAbilitare compilazione, esecuzione e server LSP per «%1»?")
                    .arg(QDir(m_projectDir).dirName()),
                tr("Abilita")))
            return;
        setTrusted(true);
    }

    // Segnala le modifiche da salvare prima di eseguire un comando che legge dal disco (spec §3)
    if (!t->filePath.isEmpty() && t->editor->isModified()) {
        if (m_autoSaveBeforeRun) {
            saveTab(activeTabIndex(), false);
        } else {
            const auto ans = ItalianDialogs::askSaveDiscardCancel(
                this, tr("Modifiche non salvate"),
                tr("Il file «%1» ha modifiche non salvate. Salvarlo prima di eseguire?")
                    .arg(QFileInfo(t->filePath).fileName()),
                tr("Esegui senza salvare"));
            if (ans == ItalianDialogs::SaveChoice::Cancel)
                return;
            if (ans == ItalianDialogs::SaveChoice::Save && !saveTab(activeTabIndex(), false))
                return;
        }
    }

    RunRequest req;
    req.languageId = t->languageId;
    req.filePath = t->filePath;
    req.draftId = t->draftId;
    req.bufferText = t->editor->utf8Text();
    // #6: un foglio senza nome o un progetto non attendibile NON deve MAI ereditare la cartella del progetto
    // (impedisce l'esecuzione di `.venv/bin/python` da una cartella non attendibile!)
    if (t->filePath.isEmpty())
        req.projectDir = (m_trusted && !m_project->isScratch() && t->ownerProjectId == m_project->id()) ? m_projectDir : QString();
    else
        req.projectDir = m_trusted ? m_projectDir : QString();
    req.selectedTarget = t->runTarget.isEmpty() ? savedRunTargetFor(t->languageId) : t->runTarget;
    req.customCommand = customRunCommandFor(t->languageId);

    setBottomPanelVisible(true);
    m_runner->run(req);
}

void MainWindow::stopExecution()
{
    if (m_runner && m_runner->isRunning())
        m_runner->stop();
}

void MainWindow::setBottomPanelVisible(bool visible)
{
    if (!m_bottomPanel)
        return;
    if (visible == m_bottomPanel->isVisible()) {
        if (visible && m_bottomPanel->currentView() == BottomPanel::View::Terminal)
            m_bottomPanel->shellTerminal()->focusTerminal();
        return;
    }
    if (!visible && m_bottomPanel->height() > 0)
        m_lastBottomHeight = m_bottomPanel->height();
    m_bottomPanel->setVisible(visible);
    if (visible) {
        const int total = qMax(height(), 600);
        const int bh = qBound(140, m_lastBottomHeight, total / 2);
        m_verticalSplit->setSizes({total - bh, bh});
        if (m_bottomPanel->currentView() == BottomPanel::View::Terminal) {
            m_bottomPanel->ensureShellStarted();
            m_bottomPanel->shellTerminal()->focusTerminal();
        }
    } else if (LatexEditor *ed = editor()) {
        ed->setFocus();
    }
    if (m_bottomPanelAction) {
        QSignalBlocker b(m_bottomPanelAction);
        m_bottomPanelAction->setChecked(visible);
    }
}

bool MainWindow::bottomPanelVisible() const
{
    return m_bottomPanel && m_bottomPanel->isVisible();
}

void MainWindow::toggleBottomPanel()
{
    setBottomPanelVisible(!bottomPanelVisible());
}

void MainWindow::wireEditorSignals(EditorTab *tab)
{
    connect(tab->editor, &LatexEditor::revisionChanged, this, [this, tab](quint64 rev) {
        onEditorRevisionChanged(tab, rev);
    });
    connect(tab->editor, &LatexEditor::lspCompletionRequested, this,
            [this, tab](quint64 rev, int cursorPos, int line0, int byteCol) {
                if (tab->filePath.isEmpty() || !m_trusted)
                    return;
                const QString rootDir = m_projectDir.isEmpty() ? QFileInfo(tab->filePath).absolutePath() : m_projectDir;
                LspClient *c = m_lsp->existingClientFor(tab->languageId, rootDir);
                if (!c || !c->isInitialized())
                    return;
                const QByteArray lineBytes = tab->editor->text(line0).toUtf8();
                c->requestCompletion(tab->filePath, rev, cursorPos, line0, byteCol, lineBytes);
            });
    connect(tab->editor, &LatexEditor::hoverRequested, this,
            [this, tab](int line0, int byteCol, const QPoint &globalPos) {
                if (tab->filePath.isEmpty() || !m_trusted)
                    return;
                const QString rootDir = m_projectDir.isEmpty() ? QFileInfo(tab->filePath).absolutePath() : m_projectDir;
                LspClient *c = m_lsp->existingClientFor(tab->languageId, rootDir);
                if (!c || !c->isInitialized())
                    return;
                c->requestHover(tab->filePath, tab->editor->revision(), line0, byteCol, tab->editor->text(line0).toUtf8(), globalPos);
            });
    connect(tab->editor, &LatexEditor::ctrlClicked, this, [this, tab](int line1, int byteCol) {
        if (tab->editor->isLatex()) {
            syncTexForwardAt(line1, byteCol, false);
            return;
        }
        if (tab->filePath.isEmpty() || !m_trusted)
            return;
        const QString rootDir = m_projectDir.isEmpty() ? QFileInfo(tab->filePath).absolutePath() : m_projectDir;
        LspClient *c = m_lsp->existingClientFor(tab->languageId, rootDir);
        if (!c || !c->isInitialized())
            return;
        c->requestDefinition(tab->filePath, tab->editor->revision(), line1 - 1, byteCol,
                             tab->editor->text(line1 - 1).toUtf8());
    });
}

void MainWindow::refreshCMakeTargetsAsync()
{
    m_cachedCmakeTargets.clear();
    if (!m_trusted || m_projectDir.isEmpty() || !QFileInfo::exists(QDir(m_projectDir).filePath(QStringLiteral("CMakeLists.txt"))))
        return;
    const QString proj = m_projectDir;
    auto *watcher = new QFutureWatcher<QStringList>(this);
    connect(watcher, &QFutureWatcher<QStringList>::finished, this, [this, watcher, proj] {
        watcher->deleteLater();
        if (m_projectDir == proj)
            m_cachedCmakeTargets = watcher->result();
    });
    watcher->setFuture(QtConcurrent::run([proj] {
        QStringList names;
        for (const auto &t : RunController::discoverCMakeTargets(proj, true))
            names << QStringLiteral("CMake: ") + t.name;
        return names;
    }));
}

void MainWindow::ensureLspForTab(EditorTab *tab)
{
    if (!tab || tab->filePath.isEmpty() || !m_trusted)
        return;
    const QString rootDir = m_projectDir.isEmpty() ? QFileInfo(tab->filePath).absolutePath() : m_projectDir;
    LspClient *c = m_lsp->clientFor(tab->languageId, rootDir);
    if (!c)
        return;
    const LanguageProfile *p = LanguageRegistry::instance().findById(tab->languageId);
    const QString lspLang = (p && !p->languageServer.languageId.isEmpty()) ? p->languageServer.languageId : tab->languageId;
    c->didOpen(tab->filePath, lspLang, tab->editor->revision(), tab->editor->utf8Text());
}

void MainWindow::notifyLspDidChange(EditorTab *tab)
{
    if (!tab || tab->filePath.isEmpty() || !m_trusted)
        return;
    const QString rootDir = m_projectDir.isEmpty() ? QFileInfo(tab->filePath).absolutePath() : m_projectDir;
    if (LspClient *c = m_lsp->existingClientFor(tab->languageId, rootDir))
        c->didChange(tab->filePath, tab->editor->revision(), tab->editor->utf8Text());
}

QString MainWindow::customRunCommandFor(const QString &langId) const
{
    QSettings s;
    const QString key = QStringLiteral("runCmd/%1/%2")
                            .arg(QString::fromUtf8(m_projectDir.toUtf8().toBase64()), langId);
    return s.value(key).toString();
}

void MainWindow::setCustomRunCommandFor(const QString &langId, const QString &cmd)
{
    QSettings s;
    const QString key = QStringLiteral("runCmd/%1/%2")
                            .arg(QString::fromUtf8(m_projectDir.toUtf8().toBase64()), langId);
    if (cmd.isEmpty())
        s.remove(key);
    else
        s.setValue(key, cmd);
}

QString MainWindow::savedRunTargetFor(const QString &langId) const
{
    QSettings s;
    const QString key = QStringLiteral("runTarget/%1/%2")
                            .arg(QString::fromUtf8(m_projectDir.toUtf8().toBase64()), langId);
    return s.value(key).toString();
}

void MainWindow::setSavedRunTargetFor(const QString &langId, const QString &target)
{
    QSettings s;
    const QString key = QStringLiteral("runTarget/%1/%2")
                            .arg(QString::fromUtf8(m_projectDir.toUtf8().toBase64()), langId);
    s.setValue(key, target);
}

void MainWindow::scheduleDraftAutosave()
{
    m_draftTimer.start();
    // I8 (#12): avvia il limite massimo di 5 s una sola volta finché non viene eseguito il flush
    if (!m_draftMaxWaitTimer.isActive())
        m_draftMaxWaitTimer.start();
    m_sessionTimer.start();
}

void MainWindow::scheduleSessionPersist()
{
    if (!m_projectDir.isEmpty())
        m_sessionTimer.start();
}

void MainWindow::flushDraftAutosave()
{
    m_draftTimer.stop();
    m_draftMaxWaitTimer.stop();
    for (int i = 0; i < m_tabs->count(); ++i) {
        EditorTab *t = tabAt(i);
        if (!t || !t->editor)
            continue;
        if (t->editor->isModified() || (t->filePath.isEmpty() && t->editor->length() > 0)) {
            int line = 0, col = 0;
            t->editor->getCursorPosition(&line, &col);
            RecoveredDraft d;
            d.instanceId = m_instanceId;
            d.draftId = t->draftId;
            // #25: conserva la cartella progetto proprietaria della scheda (mai quella di un altro progetto aperto dopo!)
            d.projectDir = t->ownerProjectDir;
            d.filePath = t->filePath;
            d.languageId = t->languageId;
            d.content = t->editor->utf8Text();
            d.cursorLine = line;
            d.cursorCol = col;
            SessionManager::saveDraft(d);
        }
    }
    if (!m_projectDir.isEmpty())
        persistSession();
}

void MainWindow::recoverDraftsIfAny(const QString &projectFilter, const QString &fileFilter)
{
    const QVector<RecoveredDraft> drafts =
        SessionManager::loadRecoverableDrafts(m_instanceId, projectFilter, fileFilter);
    if (drafts.isEmpty())
        return;
    int recoveredCount = 0;
    for (const RecoveredDraft &d : drafts) {
        // I7 (#9): adotta atomicamente; se l'adozione fallisce l'originale resta intatto su disco
        SessionManager::adoptDraft(d, m_instanceId);

        EditorTab *tab = nullptr;
        bool isConflictCopy = false;
        // Evita duplicati se la stessa draftId è già aperta
        for (int i = 0; i < m_tabs->count(); ++i) {
            EditorTab *cand = tabAt(i);
            if (cand && cand->draftId == d.draftId) {
                tab = cand;
                break;
            }
        }
        if (!tab && !d.filePath.isEmpty()) {
            const int idx = findTabByPath(d.filePath);
            if (idx >= 0) {
                EditorTab *existing = tabAt(idx);
                // #10: se questo percorso ha GIA' una bozza recuperata diversa, apri una scheda
                // di recupero separata così nessuna delle due bozze va persa!
                if (existing && !existing->hasRecoveredDraft)
                    tab = existing;
                else
                    isConflictCopy = true;
            }
        }
        if (!tab) {
            if (!isConflictCopy && m_tabs->count() == 1) {
                if (EditorTab *only = tabAt(0);
                    only && only->filePath.isEmpty() && only->editor->length() == 0 && !only->hasRecoveredDraft) {
                    tab = only;
                }
            }
            if (!tab) {
                newUntitledTab(d.languageId);
                tab = activeTab();
            }
        }
        // I3 (#1): marca hasRecoveredDraft prima del setText così il caricamento asincrono dal disco
        // non potrà mai sovrascrivere la bozza recuperata!
        tab->draftId = d.draftId;
        tab->filePath = isConflictCopy ? QString() : d.filePath;
        tab->languageId = d.languageId.isEmpty() ? QStringLiteral("text") : d.languageId;
        tab->hasRecoveredDraft = true;
        tab->loadState = LoadState::Ready;
        tab->loaded = true;
        tab->decodeLossy = false;
        tab->editor->setReadOnly(false);
        tab->editor->setLanguage(tab->languageId);
        tab->editor->setText(QString::fromUtf8(d.content));
        tab->editor->setModified(true);
        tab->editor->setCursorPosition(d.cursorLine, d.cursorCol);
        const int vis = visualIndexOfTab(tab);
        if (isConflictCopy && vis >= 0)
            m_tabs->setTabText(vis, tr("%1 (recupero)").arg(QFileInfo(d.filePath).fileName()));
        updateTabTitle(vis);
        if (tab == activeTab())
            updateEncodingBarForTab(tab);
        ++recoveredCount;
    }
    if (recoveredCount > 0) {
        statusBar()->showMessage(recoveredCount == 1
                                     ? tr("Recuperata 1 bozza dalla sessione precedente.")
                                     : tr("Recuperate %1 bozze dalla sessione precedente.").arg(recoveredCount),
                                 6000);
    }
}

void MainWindow::persistSession()
{
    if (m_project->isScratch() && m_projectDir.isEmpty())
        return;
    const ProjectId curProjId = m_project->id();
    ProjectSessionState st;
    st.projectDir = m_projectDir;
    st.activeTabIndex = 0;
    st.sidebarVisible = sidebarVisible();
    st.viewMode = int(m_viewMode);
    st.expandedFolders = m_explorer->expandedRelativePaths();
    st.pdfPage = m_pdf->currentPage();
    st.pdfZoom = m_pdf->zoomFactor();
    st.pdfFitWidth = m_pdf->fitWidth();
    st.latexMainFile = m_preview->mainRelPath();
    const EditorTab *curTab = activeTab();
    for (int i = 0; i < m_tabs->count(); ++i) {
        EditorTab *t = tabAt(i);
        if (!t)
            continue;
        // #25: persisti nella sessione del progetto SOLO le schede appartenenti a questo progetto!
        if (curProjId != 0 && t->ownerProjectId != curProjId)
            continue;
        if (t == curTab)
            st.activeTabIndex = st.tabs.size();
        TabSessionState ts;
        ts.filePath = t->filePath;
        ts.draftId = t->draftId;
        ts.languageId = t->languageId;
        ts.isPreview = t->isPreview;
        if (t->editor)
            t->editor->getCursorPosition(&ts.cursorLine, &ts.cursorCol);
        st.tabs.push_back(ts);
    }
    SessionManager::saveProjectSession(st);
}

void MainWindow::setTrusted(bool trusted)
{
    if (trusted && !m_project->isScratch()) {
        m_project->grantTrust(true);
        m_trusted = m_project->isTrusted();
    } else {
        m_trusted = trusted;
    }
    const bool sampleActive = activeTab() && activeTab()->isBuiltinSample;
    m_preview->setEnabled(m_trusted || sampleActive);
    m_trustBar->setVisible(!m_project->isScratch() && !m_trusted && !sampleActive);
    if (m_trusted && !m_project->isScratch()) {
        const QString dir = m_project->canonicalRoot();
        m_gitPanel->setProjectContext(m_project->id(), dir, true);
        LanguageRegistry::instance().reloadUserProfiles(dir + QStringLiteral("/.lesto/languages"));
        refreshCMakeTargetsAsync();
        if (EditorTab *t = activeTab(); t && t->loaded && t->editor->isLatex())
            m_preview->requestDraftNow();
    }
    refreshStatus();
}

void MainWindow::loadBibKeysForTab(EditorTab *tab)
{
    if (!tab || !tab->editor || tab->filePath.isEmpty())
        return;
    const QString projDir = m_preview->projectDir().isEmpty() ? QFileInfo(tab->filePath).absolutePath() : m_preview->projectDir();
    const QString mainRel = m_preview->mainRelPath().isEmpty() ? QFileInfo(tab->filePath).fileName() : m_preview->mainRelPath();
    const QHash<QString, QByteArray> overlays = openLatexOverlays();
    auto *watcher = new QFutureWatcher<LatexProjectIndex>(this);
    QPointer<LatexEditor> edGuard(tab->editor);
    connect(watcher, &QFutureWatcher<LatexProjectIndex>::finished, this, [watcher, edGuard] {
        watcher->deleteLater();
        if (!edGuard)
            return;
        const LatexProjectIndex idx = watcher->result();
        edGuard->setBibKeys(idx.bibKeys);
        edGuard->setProjectLabels(idx.labels);
    });
    watcher->setFuture(QtConcurrent::run([projDir, mainRel, overlays] {
        return LatexProject::indexProject(projDir, mainRel, overlays);
    }));
}

QHash<QString, QByteArray> MainWindow::openLatexOverlays() const
{
    QHash<QString, QByteArray> overlays;
    const QString projDir = m_preview->projectDir();
    if (projDir.isEmpty())
        return overlays;
    const QDir dir(projDir);
    for (const EditorTab *t : m_tabList) {
        if (!t || !t->editor || !t->loaded)
            continue;
        if (t->filePath.isEmpty()) {
            if (t == activeTab() && t->editor->isLatex())
                overlays.insert(m_preview->mainRelPath(), t->editor->utf8Text());
            continue;
        }
        const QString rel = QDir::cleanPath(dir.relativeFilePath(t->filePath));
        if (!rel.startsWith(QLatin1String("..")))
            overlays.insert(rel, t->editor->utf8Text());
    }
    return overlays;
}

void MainWindow::setRememberedLatexMain(const QString &chapterRelPath, const QString &mainRelPath)
{
    if (m_projectDir.isEmpty() || chapterRelPath.isEmpty() || mainRelPath.isEmpty())
        return;
    QSettings s;
    const QString key = QStringLiteral("latexRoot/%1/%2")
                            .arg(QString::fromUtf8(m_projectDir.toUtf8().toBase64()), chapterRelPath);
    s.setValue(key, mainRelPath);
}

void MainWindow::configureLatexProjectForTab(EditorTab *tab, bool interactiveAmbiguity)
{
    if (!tab || !tab->editor || !tab->editor->isLatex())
        return;
    if (tab->filePath.isEmpty()) {
        const QString scratchDir =
            QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/lesto/scratch");
        QDir().mkpath(scratchDir);
        m_preview->setProject(scratchDir, tab->draftId + QStringLiteral(".tex"));
        return;
    }

    const QFileInfo fi(tab->filePath);
    const QString projDir = (!m_projectDir.isEmpty() && fi.absoluteFilePath().startsWith(QDir(m_projectDir).absolutePath() + '/'))
                                ? m_projectDir
                                : fi.absolutePath();
    const QString relChapter = QDir::cleanPath(QDir(projDir).relativeFilePath(fi.absoluteFilePath()));

    QSettings s;
    const QString key = QStringLiteral("latexRoot/%1/%2")
                            .arg(QString::fromUtf8(projDir.toUtf8().toBase64()), relChapter);
    const QString remembered = s.value(key).toString();

    const LatexRootResolution res = LatexProject::resolveMainDocument(projDir, fi.absoluteFilePath(), remembered);
    QString chosenMain = res.mainRelPath;

    if (res.needsUserChoice && interactiveAmbiguity && res.candidateRoots.size() > 1) {
        bool ok = false;
        const QString picked = QInputDialog::getItem(
            this, tr("Scegli il documento principale"),
            tr("Più documenti includono «%1».\nQuale documento principale compilare? (La scelta verrà ricordata)")
                .arg(relChapter),
            res.candidateRoots, 0, false, &ok);
        if (ok && !picked.isEmpty()) {
            chosenMain = picked;
            s.setValue(key, chosenMain);
        }
    }

    if (m_preview->projectDir() != projDir || m_preview->mainRelPath() != chosenMain)
        m_preview->setProject(projDir, chosenMain);
}

void MainWindow::chooseLatexMainDocumentInteractive()
{
    EditorTab *t = activeTab();
    if (!t || t->filePath.isEmpty())
        return;
    const QString projDir = m_preview->projectDir().isEmpty() ? QFileInfo(t->filePath).absolutePath() : m_preview->projectDir();
    const QString picked = QFileDialog::getOpenFileName(this, tr("Scegli documento principale LaTeX"), projDir,
                                                        tr("LaTeX (*.tex)"));
    if (picked.isEmpty())
        return;
    const QString relMain = QDir::cleanPath(QDir(projDir).relativeFilePath(picked));
    const QString relChap = QDir::cleanPath(QDir(projDir).relativeFilePath(t->filePath));
    setRememberedLatexMain(relChap, relMain);
    m_preview->setProject(projDir, relMain);
    loadBibKeysForTab(t);
    m_preview->requestDraftNow();
}

bool MainWindow::isSyncTexMapStale() const
{
    const EditorTab *t = activeTab();
    if (!t || !t->editor || !t->editor->isLatex() || !m_pdf->hasDocument())
        return false;
    return m_pdf->displayedRevision() != t->editor->revision();
}

void MainWindow::updateSyncTexStaleIndicator()
{
    if (!m_syncStaleBtn)
        return;
    // Mostra solo se esiste già un PDF ma la revisione mostrata è superata e non si sta compilando
    const bool stale = isSyncTexMapStale() && m_preview->state() == PreviewController::State::Idle;
    m_syncStaleBtn->setVisible(stale);
}

void MainWindow::syncTexForwardAt(int line1Based, int col0Based, bool isAutomatic)
{
    EditorTab *t = activeTab();
    if (!t || !t->editor || !t->editor->isLatex() || t->filePath.isEmpty() || m_displayedPdfPath.isEmpty())
        return;
    // Regola §6.6: lo scorrimento manuale ha precedenza sul movimento automatico
    if (isAutomatic && m_pdf->manualScrollActive())
        return;
    if (isSyncTexMapStale()) {
        updateSyncTexStaleIndicator();
        statusBar()->showMessage(tr("La mappa SyncTeX si riferisce alla revisione precedente: aggiorna per precisione esatta."), 4000);
    }
    m_syncTex->forwardSearch(m_preview->projectDir(), m_preview->mirrorSrcDir(),
                             m_displayedPdfPath, t->filePath, line1Based, col0Based);
}

void MainWindow::syncTexInverseAt(int page1Based, double xPt, double yPt)
{
    if (m_displayedPdfPath.isEmpty())
        return;
    if (isSyncTexMapStale()) {
        updateSyncTexStaleIndicator();
        statusBar()->showMessage(tr("Mappa SyncTeX riferita alla revisione precedente: puoi aggiornarla dalla barra del PDF."), 4000);
    }
    m_syncTex->inverseSearch(m_preview->projectDir(), m_preview->mirrorSrcDir(),
                             m_displayedPdfPath, page1Based, xPt, yPt);
}

void MainWindow::openSampleLatexDocument()
{
    const QString dest = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/esempio");
    QString src = QStringLiteral(LESTO_SOURCE_SAMPLES_DIR);
    if (!QFileInfo::exists(src + QStringLiteral("/dimostrazione.tex")))
        src = QStringLiteral(LESTO_INSTALLED_SAMPLES_DIR);
    QDir().mkpath(dest);
    for (const QString &f : {QStringLiteral("dimostrazione.tex"), QStringLiteral("riferimenti.bib")}) {
        if (!QFileInfo::exists(dest + '/' + f))
            QFile::copy(src + '/' + f, dest + '/' + f);
        QFile(dest + '/' + f).setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup |
                                             QFileDevice::ReadOther);
    }
    const QString samplePath = dest + QStringLiteral("/dimostrazione.tex");
    // #5: apri l'esempio in modo isolato (BuiltinSample), SENZA concedere fiducia al progetto corrente!
    const bool hadProject = !m_project->isScratch();
    openFile(samplePath, false, false);
    if (!hadProject) {
        // Non trasformare la cartella esempio in un progetto utente attendibile
        m_project->closeProject();
        m_projectDir.clear();
        m_trusted = false;
        m_gitPanel->setProjectContext(0, {}, false);
        updateTopBar();
        updateProjectMenu();
    }
    if (EditorTab *t = activeTab(); t && t->filePath == QFileInfo(samplePath).absoluteFilePath()) {
        t->isBuiltinSample = true;
        t->ownerProjectId = 0;
        t->ownerProjectDir.clear();
        m_preview->setEnabled(true);
        m_trustBar->hide();
        m_preview->requestDraftNow();
    }
}

void MainWindow::setSimulatedDelay(int ms)
{
    m_preview->setSimulatedDelayMs(ms);
    QSignalBlocker block(m_slowAction);
    m_slowAction->setChecked(ms > 0);
}

void MainWindow::onResult(const CompileResult &r)
{
    const ThemePalette &pal = ThemeManager::instance().palette();
    m_lastResult = r;
    if (m_logView->isVisible())
        m_logView->setPlainText(r.log);
    LatexEditor *ed = editor();
    if (r.ok) {
        m_lastFailed = false;
        m_displayedPdfPath = r.pdfPath;
        m_pdf->showRevision(r.pdfPath, r.rev, r.editedAt);
        if (ed)
            ed->clearErrors();
        m_errorLine = 0;
        m_errorFile.clear();
        if (r.summary.undefinedReferences) {
            m_errorIsWarning = true;
            m_errorLabel->setText(r.kind == CompileResult::Draft
                                      ? tr("Riferimenti o numeri di pagina da aggiornare: premi F5 per la compilazione completa.")
                                      : tr("Riferimenti irrisolti nel documento: controlla etichette e citazioni."));
            m_errorLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.warningFg.name()));
        } else {
            m_errorIsWarning = false;
            m_errorLabel->clear();
        }
    } else {
        m_lastFailed = true;
        m_errorIsWarning = false;
        QString text;
        m_errorLine = 0;
        m_errorFile.clear();
        if (!r.summary.errors.isEmpty()) {
            const LatexMessage &e = r.summary.errors.first();
            m_errorFile = e.file.isEmpty() ? m_preview->mainRelPath() : e.file;
            m_errorLine = e.line;
            text = e.line > 0 ? tr("%1, riga %2: %3").arg(m_errorFile).arg(e.line).arg(e.message) : e.message;
            const bool sameFile = activeTab() && !activeTab()->filePath.isEmpty() &&
                                  (QFileInfo(activeTab()->filePath).fileName() == QFileInfo(m_errorFile).fileName());
            if (ed && m_errorLine > 0 && (sameFile || e.file.isEmpty()))
                ed->showError(m_errorLine, e.message);
        } else {
            text = r.failure.isEmpty() ? tr("Compilazione non riuscita") : r.failure;
        }
        m_errorLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.errorFg.name()));
        m_errorLabel->setText(m_errorLine > 0
                                  ? QStringLiteral("<a href=\"#\" style=\"color:%1\">%2</a>")
                                        .arg(pal.errorFg.name(), text.toHtmlEscaped())
                                  : text.toHtmlEscaped());
        if (!m_pdf->hasDocument())
            m_pdf->setPlaceholder(tr("Nessun PDF ancora prodotto.\n\n%1").arg(text));
    }
    if (r.kind == CompileResult::Full && m_exportRequested)
        finishExport(r);
    refreshStatus();
}

void MainWindow::refreshStatus()
{
    const ThemePalette &pal = ThemeManager::instance().palette();
    QString text;
    QColor color = pal.fgMuted;
    const quint64 shown = m_pdf->displayedRevision();
    const bool hasPdf = m_pdf->hasDocument();
    const quint64 edRev = editor() ? editor()->revision() : 0;

    if (!m_preview->isEnabled()) {
        text = tr("Compilazione disattivata");
    } else if (m_preview->state() == PreviewController::State::Compiling) {
        text = tr("In compilazione");
        color = pal.accentText;
    } else if (m_lastFailed && m_preview->newestDeliveredRev() == edRev) {
        text = hasPdf ? tr("Ultima versione valida") : tr("Errore di compilazione");
        color = pal.errorFg;
    } else if (hasPdf && shown == edRev && !m_pdf->pendingRevision()) {
        text = tr("PDF aggiornato");
        color = pal.successFg;
    } else {
        text = tr("Bozza");
    }
    m_statusChip->setText(QStringLiteral("● ") + text);
    m_statusChip->setStyleSheet(QStringLiteral("QToolButton { color: %1; font-weight: 600; }").arg(color.name()));

    QStringList info;
    if (hasPdf) {
        info << tr("pag. %1/%2").arg(m_pdf->currentPage() + 1).arg(m_pdf->pageCount());
        info << tr("zoom %1%").arg(qRound(m_pdf->zoomFactor() * 100));
        info << tr("rev. %1").arg(shown);
    }
    if (m_lastVisibleMs >= 0)
        info << tr("ultima anteprima %1 ms").arg(qRound(m_lastVisibleMs));
    m_pdfInfo->setText(info.join(QStringLiteral(" · ")));
}

void MainWindow::showDetails()
{
    const CompileResult &r = m_lastResult;
    QString t;
    if (r.rev == 0 && r.command.isEmpty()) {
        t = tr("Nessuna compilazione ancora.");
    } else {
        t = tr("Revisione %1 (%2), %3\n")
                .arg(r.rev)
                .arg(r.kind == CompileResult::Full ? tr("completa") : tr("anteprima"))
                .arg(r.ok ? tr("riuscita") : tr("non riuscita"));
        t += tr("Motore: %1\nPausa: %2 ms · coda: %3 ms · copia privata: %4 ms\n")
                 .arg(r.engine)
                 .arg(qRound(r.requestedAt - r.editedAt))
                 .arg(qRound(r.startedAt - r.requestedAt))
                 .arg(qRound(r.syncMs));
        if (r.simulatedMs > 0)
            t += tr("Ritardo simulato: %1 ms\n").arg(qRound(r.simulatedMs));
        t += tr("Compilazione: %1 ms · lettura log e PDF: %2 ms\n").arg(qRound(r.compileMs)).arg(qRound(r.postMs));
        if (m_lastVisibleMs >= 0)
            t += tr("Ultimo tasto → pagina visibile: %1 ms\n").arg(qRound(m_lastVisibleMs));
        t += tr("Comando: %1\nCartella privata: %2").arg(r.command, m_preview->cacheDir());
    }
    QToolTip::showText(m_statusChip->mapToGlobal(QPoint(0, m_statusChip->height())), t, m_statusChip);
}

void MainWindow::exportPdf()
{
    m_exportRequested = true;
    m_preview->requestFull();
}

void MainWindow::finishExport(const CompileResult &r)
{
    m_exportRequested = false;
    if (!r.ok) {
        if (m_exportPathOverride.isEmpty())
            QMessageBox::warning(this, tr("Esportazione non riuscita"),
                                 tr("La compilazione completa non è riuscita: %1").arg(m_errorLabel->text()));
        return;
    }
    QString target = m_exportPathOverride;
    if (target.isEmpty()) {
        const QString p = activeTab() ? activeTab()->filePath : QString();
        const QFileInfo fi(p.isEmpty() ? QStringLiteral("documento.tex") : p);
        target = QFileDialog::getSaveFileName(this, tr("Esporta PDF"), fi.absolutePath() + '/' + fi.completeBaseName() + ".pdf",
                                              tr("PDF (*.pdf)"));
        if (target.isEmpty())
            return;
    }
    QFile src(r.pdfPath);
    QSaveFile dst(target);
    if (!src.open(QIODevice::ReadOnly) || !dst.open(QIODevice::WriteOnly) || dst.write(src.readAll()) < 0 || !dst.commit()) {
        QMessageBox::warning(this, tr("Esportazione non riuscita"), tr("Impossibile scrivere %1").arg(target));
        return;
    }
    const quint64 curRev = editor() ? editor()->revision() : 0;
    if (r.rev != curRev && m_exportPathOverride.isEmpty())
        QMessageBox::information(this, tr("PDF esportato"),
                                 tr("Il testo è cambiato durante la preparazione: il PDF esportato corrisponde alla "
                                    "revisione %1, non alle modifiche successive.").arg(r.rev));
    statusBar()->showMessage(tr("PDF esportato in %1").arg(target), 5000);
}

void MainWindow::setViewMode(ViewMode mode)
{
    if (m_viewMode == ViewMode::Split)
        m_splitSizes = m_workSplit->sizes();
    m_viewMode = mode;

    EditorTab *t = activeTab();
    const bool isLatex = t && t->editor && t->editor->isLatex();
    if (isLatex) {
        m_tabs->setVisible(mode != ViewMode::PdfOnly);
        m_pdfPane->setVisible(mode != ViewMode::SourceOnly);
        if (mode == ViewMode::Split) {
            const int half = qMax(200, m_workSplit->width() / 2);
            const int diffW = m_diffPane->isVisible() ? qMax(260, m_workSplit->width() / 3) : 0;
            if (m_splitSizes.size() == 3 && m_splitSizes[0] > 0 && m_splitSizes[2] > 0)
                m_workSplit->setSizes({m_splitSizes[0], diffW, m_splitSizes[2]});
            else
                m_workSplit->setSizes({half, diffW, half});
            enforceSmallScreenRule();
        }
        if (mode == ViewMode::PdfOnly)
            m_pdf->setFocus();
        else if (t->editor)
            t->editor->setFocus();
    } else {
        m_tabs->setVisible(true);
        m_pdfPane->setVisible(false);
        m_errorLabel->clear();
    }

    const QString projKeyDir = !m_projectDir.isEmpty() ? m_projectDir
                               : (t && !t->filePath.isEmpty() ? QFileInfo(t->filePath).absolutePath() : QString());
    if (!projKeyDir.isEmpty()) {
        QSettings settings;
        settings.setValue("view/" + QString::fromUtf8(projKeyDir.toUtf8().toBase64()), int(mode));
    }
}

void MainWindow::toggleSingleView()
{
    setViewMode(m_viewMode == ViewMode::SourceOnly ? ViewMode::PdfOnly : ViewMode::SourceOnly);
}

int MainWindow::tabCount() const { return m_tabs ? m_tabs->count() : 0; }
int MainWindow::activeTabIndex() const { return m_tabs ? m_tabs->currentIndex() : -1; }

EditorTab *MainWindow::activeTab()
{
    return m_tabs ? tabForWidget(m_tabs->currentWidget()) : nullptr;
}

const EditorTab *MainWindow::activeTab() const
{
    return m_tabs ? tabForWidget(m_tabs->currentWidget()) : nullptr;
}

EditorTab *MainWindow::tabAt(int index)
{
    return (m_tabs && index >= 0 && index < m_tabs->count()) ? tabForWidget(m_tabs->widget(index)) : nullptr;
}

LatexEditor *MainWindow::editor() const
{
    const EditorTab *t = activeTab();
    return t ? t->editor : nullptr;
}

bool MainWindow::fileLoaded() const
{
    const EditorTab *t = activeTab();
    return t && t->loaded;
}

QString MainWindow::statusText() const { return m_statusChip->text(); }
QString MainWindow::errorText() const { return m_errorLabel->text(); }
QString MainWindow::gitButtonText() const { return m_gitBtn ? m_gitBtn->text() : QString(); }

void MainWindow::closeEvent(QCloseEvent *e)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        EditorTab *t = tabAt(i);
        if (t && t->editor && t->editor->isModified()) {
            const QString name = t->filePath.isEmpty() ? m_tabs->tabText(i) : QFileInfo(t->filePath).fileName();
            const auto answer = ItalianDialogs::askSaveDiscardCancel(
                this, tr("Modifiche non salvate"), tr("Salvare le modifiche a %1?").arg(name));
            if (answer == ItalianDialogs::SaveChoice::Cancel) {
                e->ignore();
                return;
            }
            if (answer == ItalianDialogs::SaveChoice::Save && !saveTab(i, false)) {
                e->ignore();
                return;
            }
        }
    }
    if (m_runner && m_runner->isRunning())
        m_runner->stop();
    if (m_lsp)
        m_lsp->shutdownAll();
    persistSession();
    // Pulisce SOLO le bozze e la registrazione di QUESTA istanza (mai le bozze di altre istanze o non recuperate!)
    SessionManager::clearInstanceDrafts(m_instanceId);
    SessionManager::unregisterInstance(m_instanceId);
    TimingLog::instance().flush();
    e->accept();
}
