#include "MainWindow.h"

#include "CursorStatus.h"

#include <QRegularExpression>
#include "Icons.h"

#include "BottomPanel.h"
#include "DiffView.h"
#include "EditorTabStrip.h"
#include "FileExplorer.h"
#include "FindReplaceBar.h"
#include "GitPanel.h"
#include "LanguageProfile.h"
#include "LanguageSelector.h"
#include "LatexCoordinator.h"
#include "LatexEditor.h"
#include "LspClient.h"
#include "MarkdownPreviewPane.h"
#include "NotificationBanners.h"
#include "PdfDocumentTab.h"
#include "PdfPreviewPane.h"
#include "PdfView.h"
#include "QuickOpenDialog.h"
#include "RunController.h"
#include "SearchPanel.h"
#include "SessionCoordinator.h"
#include "SessionManager.h"
#include "SyncTex.h"
#include "TerminalWidget.h"
#include "ThemeManager.h"
#include "WorkspaceRunCoordinator.h"
#include "WorkspaceSidebar.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    m_instanceId = SessionManager::createInstanceId();
    SessionManager::registerInstance(m_instanceId);

    m_project = new ProjectContext(this);
    m_docs = new DocumentController(m_instanceId, this);
    m_session = new SessionCoordinator(m_instanceId, m_docs, m_project, this);

    buildUi();
    m_latex = new LatexCoordinator(m_docs, m_project, m_pdfPane->pdfView(), this, [this] { return activeTab(); }, this);
    m_latex->setInstanceId(m_instanceId);
    m_runCoord = new WorkspaceRunCoordinator(m_docs, m_project, m_bottomPanel, this, [this] { return activeTab(); }, this);

    buildMenus();
    wireCoordinators();

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](bool) { applyTheme(); });
    applyTheme();

    const bool inv = QSettings().value(QStringLiteral("pdf/invertPages"), false).toBool();
    m_pdfPane->setInvertPagesChecked(inv);
    if (m_invertPdfAction)
        m_invertPdfAction->setChecked(inv);

    setSidebarVisible(false);
    newUntitledTab(QStringLiteral("text"));
    updateProjectMenu();
    updateTopBar();
    refreshStatus();
}

MainWindow::~MainWindow()
{
    m_runCoord->stopExecution();
    m_runCoord->shutdownAllLsp();
    m_latex->preview()->setEnabled(false);
}

void MainWindow::wireCoordinators()
{
    connect(m_docs, &DocumentController::documentCreated, this, [this](DocumentId id, LatexEditor *) {
        DocumentRecord *d = m_docs->record(id);
        if (!d || !d->tabWidget())
            return;
        m_tabs->addDocumentTab(id, true);
        if (d->editor) {
            if (m_editMenu)
                d->editor->setAutoCloseEnabled(m_editMenu->isAutoCloseChecked());
            m_runCoord->wireEditorLspSignals(d, [this](int line, int col) { syncTexForwardAt(line, col, false); });
        } else if (auto *pdfTab = qobject_cast<PdfDocumentTab *>(d->customWidget.data())) {
            connect(pdfTab, &PdfDocumentTab::viewStateChanged, m_session, &SessionCoordinator::schedulePersist);
        }
        m_session->recordMru(id);
    });

    connect(m_docs, &DocumentController::documentWidgetReplaced, this,
            [this](DocumentId id, QWidget *oldWidget, QWidget *newWidget) {
                m_tabs->replaceDocumentWidget(id, oldWidget, newWidget);
                if (DocumentRecord *d = m_docs->record(id); d && d->editor && id == m_tabs->activeDocId())
                    activateReadyDocument(d, false);
            });

    connect(m_docs, &DocumentController::documentReused, this, [this](DocumentId id) {
        m_tabs->updateDocumentTitle(id);
        if (const int idx = m_tabs->visualIndexOfDoc(id); idx >= 0)
            m_tabs->setCurrentIndex(idx);
    });

    connect(m_docs, &DocumentController::documentClosing, this,
            [this](DocumentId id, const QString &oldPath, const QString &langId, ProjectId) {
                if (const DocumentRecord *d = m_docs->record(id); d && !oldPath.isEmpty())
                    m_runCoord->notifyLspDidClose(oldPath, langId, d->ownerProjectDir);
                m_session->removeMru(id);
                m_tabs->removeDocumentTab(id);
                onCurrentTabChanged(m_tabs->currentIndex());
            });

    connect(m_docs, &DocumentController::documentTitleChanged, this, [this](DocumentId id) {
        m_tabs->updateDocumentTitle(id);
        if (id == m_tabs->activeDocId()) {
            updateBannersForDoc(m_docs->record(id));
            updateTopBar();
        }
    });

    connect(m_docs, &DocumentController::documentEdited, this, [this](DocumentId id, quint64) {
        DocumentRecord *rec = m_docs->record(id);
        if (!rec || !rec->editor || id != m_tabs->activeDocId() || rec->loadState != LoadState::Ready)
            return;
        if (rec->editor->isLatex()) {
            m_latex->notifyActiveSourceEdited(rec);
            m_pdfPane->setSyncStaleVisible(m_latex->isSyncTexMapStale());
        } else if (rec->languageId == QLatin1String("markdown")) {
            syncMarkdownPreviewForDoc(rec, false);
        } else {
            m_runCoord->scheduleLspDidChange();
        }
    });

    connect(m_docs, &DocumentController::documentReady, this, [this](DocumentId id, int, int) {
        DocumentRecord *d = m_docs->record(id);
        if (!d)
            return;
        m_tabs->updateDocumentTitle(id);
        if (id == m_tabs->activeDocId()) {
            activateReadyDocument(d, false);
            if (d->editor)
                d->editor->setFocus();
            emit fileOpened();
        }
    });

    connect(m_docs, &DocumentController::documentLoadFailed, this, [this](DocumentId id, const QString &err) {
        m_tabs->updateDocumentTitle(id);
        if (id == m_tabs->activeDocId()) {
            updateBannersForDoc(m_docs->record(id));
            statusBar()->showMessage(tr("Errore lettura file: %1").arg(err), 6000);
        }
    });

    connect(m_docs, &DocumentController::documentDecodeIssue, this, [this](DocumentId id, const QString &) {
        if (id == m_tabs->activeDocId())
            updateBannersForDoc(m_docs->record(id));
    });

    connect(m_docs, &DocumentController::documentSaved, this, [this](DocumentId id, const QString &) {
        DocumentRecord *d = m_docs->record(id);
        if (!d)
            return;
        m_tabs->updateDocumentTitle(id);
        if (id == m_tabs->activeDocId()) {
            updateBannersForDoc(d);
            updateTopBar();
        }
        if (d->editor && d->editor->isLatex()) {
            if (isProjectTrusted() || d->isBuiltinSample || m_project->isScratch())
                m_latex->preview()->notifySaved();
        } else {
            m_runCoord->notifyLspDidSave(d);
        }
        if (!m_project->isScratch())
            m_sidebar->gitPanel()->refreshNow();
        m_session->schedulePersist();
    });

    connect(m_docs, &DocumentController::documentConflict, this, [this](DocumentId id, const DiskVersion &) {
        if (id == m_tabs->activeDocId()) {
            updateBannersForDoc(m_docs->record(id));
            statusBar()->showMessage(tr("Il file è cambiato sul disco mentre ha modifiche non salvate."), 5000);
        }
    });

    connect(m_docs, &DocumentController::draftPersistenceFailed, this, [this](DocumentId id, const QString &err) {
        if (id == m_tabs->activeDocId())
            updateBannersForDoc(m_docs->record(id));
        statusBar()->showMessage(tr("Autosalvataggio bozza non riuscito: %1").arg(err), 6000);
    });

    connect(m_docs, &DocumentController::draftPersistenceRecovered, this, [this](DocumentId id) {
        if (id == m_tabs->activeDocId())
            updateBannersForDoc(m_docs->record(id));
    });

    // LatexCoordinator
    connect(m_latex, &LatexCoordinator::statusChanged, this, &MainWindow::refreshStatus);
    connect(m_latex, &LatexCoordinator::errorBannerChanged, this, [this](const QString &html, const QColor &color) {
        m_errorLabel->setStyleSheet(color.isValid() ? QStringLiteral("color: %1;").arg(color.name()) : QString());
        m_errorLabel->setText(html);
    });
    connect(m_latex, &LatexCoordinator::slowCompilesDetected, this, [this](bool slow, int debounceMs) {
        m_hintLabel->setText(
            slow ? tr("Compilazioni lente: attesa %1 ms — usa «Aggiorna al salvataggio» se preferisci").arg(debounceMs)
                 : QString());
        m_hintLabel->setVisible(slow);
    });
    connect(m_latex, &LatexCoordinator::statusMessage, this,
            [this](const QString &msg, int ms) { statusBar()->showMessage(msg, ms); });
    connect(m_latex, &LatexCoordinator::logUpdated, this, [this](const QString &log) {
        if (m_logView->isVisible())
            m_logView->setPlainText(log);
    });
    connect(m_latex, &LatexCoordinator::openLocationRequested, this,
            [this](const QString &absPath, int line1Based, int col0Based) {
                openFile(absPath, isProjectTrusted(), false, line1Based, col0Based);
            });

    // WorkspaceRunCoordinator
    connect(m_runCoord->runController(), &RunController::runStarted, this, [this](const QString &) {
        if (m_stopAction)
            m_stopAction->setEnabled(true);
        updateTopBar();
    });
    connect(m_runCoord->runController(), &RunController::runFinished, this, [this](int, bool) {
        if (m_stopAction)
            m_stopAction->setEnabled(false);
        updateTopBar();
    });
    connect(m_runCoord->runController(), &RunController::runError, m_banners, &NotificationBanners::showToolWarning);
    connect(m_runCoord, &WorkspaceRunCoordinator::lspWarning, m_banners, &NotificationBanners::showToolWarning);
    connect(m_runCoord, &WorkspaceRunCoordinator::statusMessage, this,
            [this](const QString &msg, int ms) { statusBar()->showMessage(msg, ms); });
    connect(m_runCoord, &WorkspaceRunCoordinator::showBottomPanelRequested, this,
            [this] { setBottomPanelVisible(true); });
    connect(m_runCoord, &WorkspaceRunCoordinator::openLocationRequested, this,
            [this](const QString &absPath, int line1Based, int col0Based) {
                openFile(absPath, isProjectTrusted(), false, line1Based, col0Based);
            });

    connect(m_session, &SessionCoordinator::persistRequested, this, &MainWindow::persistSession);
}

void MainWindow::buildUi()
{
    resize(1280, 800);
    setWindowTitle(QStringLiteral("Lesto"));

    auto *top = addToolBar(tr("Principale"));
    top->setMovable(false);
    top->setFloatable(false);

    m_projectBtn = new QToolButton;
    m_projectBtn->setText(tr("Nessun progetto"));
    m_projectBtn->setProperty("dropdown", true);
    m_projectBtn->setPopupMode(QToolButton::InstantPopup);
    m_projectBtn->setStyleSheet(QStringLiteral("font-weight: 600;"));
    m_projectMenu = new QMenu(m_projectBtn);
    m_projectBtn->setMenu(m_projectMenu);
    top->addWidget(m_projectBtn);

    m_langBtn = new QToolButton;
    m_langBtn->setText(tr("Testo semplice"));
    m_langBtn->setProperty("dropdown", true);
    m_langBtn->setToolTip(tr("Cambia linguaggio, nuova prova o configura strumenti (Ctrl+L)"));
    connect(m_langBtn, &QToolButton::clicked, this, &MainWindow::openLanguageSelector);
    top->addWidget(m_langBtn);

    m_runAction = new QAction(tr("Esegui"), this);
    m_runAction->setShortcut(Qt::Key_F5);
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
        if (sidebarVisible() && m_sidebar->currentView() == WorkspaceSidebar::View::Git)
            setSidebarVisible(false);
        else
            showSidebarView(SidebarView::Git);
    });
    top->addWidget(m_gitBtn);

    auto *central = new QWidget;
    auto *cl = new QVBoxLayout(central);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(0);

    m_banners = new NotificationBanners;
    connect(m_banners, &NotificationBanners::enableTrustRequested, this, [this] { setTrusted(true); });
    connect(m_banners, &NotificationBanners::compareExternalRequested, this, [this] {
        if (const DocumentId id = m_tabs->activeDocId(); id != 0)
            compareExternalChange(id);
    });
    connect(m_banners, &NotificationBanners::reloadFromDiskRequested, this, [this] {
        if (const DocumentId id = m_tabs->activeDocId(); id != 0) {
            m_docs->reloadFromDisk(id);
            updateBannersForDoc(activeTab());
        }
    });
    connect(m_banners, &NotificationBanners::dismissConflictRequested, this, [this] {
        if (DocumentRecord *d = activeTab())
            d->externalConflict = false;
    });
    connect(m_banners, &NotificationBanners::configureToolRequested, this, [this] {
        if (DocumentRecord *d = activeTab()) {
            if (!m_langPopup)
                m_langPopup = new LanguageSelectorPopup(this);
            m_langPopup->openToolConfigDialog(d->languageId, this);
            updateTopBar();
        }
    });
    connect(m_banners, &NotificationBanners::acceptLanguageProposalRequested, this, [this] {
        if (DocumentRecord *d = activeTab(); d && !d->proposedLanguageId.isEmpty()) {
            const QString id = d->proposedLanguageId;
            d->proposedLanguageId.clear();
            setActiveTabLanguage(id);
        }
    });
    connect(m_banners, &NotificationBanners::dismissLanguageProposalRequested, this, [this] {
        if (DocumentRecord *d = activeTab()) {
            d->proposalDismissed = true;
            d->proposedLanguageId.clear();
        }
    });
    connect(m_banners, &NotificationBanners::reopenEncodingRequested, this,
            [this](TextEncoding enc) { reopenTabWithEncoding(activeTabIndex(), enc); });
    connect(m_banners, &NotificationBanners::retryDraftSaveRequested, m_docs, &DocumentController::flushDrafts);
    cl->addWidget(m_banners);

    m_outerSplit = new QSplitter(Qt::Horizontal);
    m_outerSplit->setChildrenCollapsible(false);

    m_sidebar = new WorkspaceSidebar;
    connect(m_sidebar, &WorkspaceSidebar::closeRequested, this, [this] { setSidebarVisible(false); });
    connect(m_sidebar->gitPanel(), &GitPanel::enableProjectTrustRequested, this, [this] { setTrusted(true); });
    connect(m_sidebar->gitPanel(), &GitPanel::statusSummaryChanged, this,
            [this](const QString &branch, int count, bool isRepo) {
                m_gitBtn->setText(!isRepo ? tr("Git")
                                          : (count > 0 ? tr("Git · %1 · %2").arg(branch).arg(count)
                                                       : tr("Git · %1").arg(branch)));
                m_gitBtn->setToolTip(!isRepo ? tr("Nessun repository Git (Ctrl+Shift+G)")
                                             : tr("Ramo %1, %2 modifiche locali (Ctrl+Shift+G)").arg(branch).arg(count));
            });
    connect(m_sidebar->gitPanel(), &GitPanel::openClonedFolderRequested, this,
            [this](const QString &dir) { openFolder(dir, false); });
    connect(m_sidebar->explorer(), &FileExplorer::fileSingleClicked, this,
            [this](const QString &p) { openFile(p, isProjectTrusted(), true); });
    connect(m_sidebar->explorer(), &FileExplorer::fileDoubleClicked, this,
            [this](const QString &p) { openFile(p, isProjectTrusted(), false); });
    connect(m_sidebar->explorer(), &FileExplorer::fileCreated, this,
            [this](const QString &p) { openFile(p, isProjectTrusted(), false); });
    connect(m_sidebar->explorer(), &FileExplorer::pathRenamed, this, [this](const QString &oldP, const QString &newP) {
        if (m_docs->onPathRenamed(oldP, newP))
            persistSession();
    });
    connect(m_sidebar->explorer(), &FileExplorer::pathDeleted, m_docs, &DocumentController::onPathDeleted);
    connect(m_sidebar->explorer(), &FileExplorer::openTerminalRequested, this, [this](const QString &dirPath) {
        setBottomPanelVisible(true);
        m_bottomPanel->openTerminalInDir(dirPath);
    });
    connect(m_sidebar->searchPanel(), &SearchPanel::matchActivated, this,
            [this](const QString &p, int line, int col) { openFile(p, isProjectTrusted(), false, line, col); });
    m_outerSplit->addWidget(m_sidebar);

    m_workSplit = new QSplitter(Qt::Horizontal);
    m_workSplit->setChildrenCollapsible(false);

    m_editorArea = new QWidget;
    m_editorAreaLayout = new QVBoxLayout(m_editorArea);
    m_editorAreaLayout->setContentsMargins(0, 0, 0, 0);
    m_editorAreaLayout->setSpacing(0);

    m_tabs = new EditorTabStrip(m_docs);
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_tabs, &EditorTabStrip::tabOrderChanged, m_session, &SessionCoordinator::schedulePersist);
    connect(m_tabs, &EditorTabStrip::previewPromoteRequested, this, &MainWindow::promotePreviewTab);
    m_editorAreaLayout->addWidget(m_tabs, 1);
    m_workSplit->addWidget(m_editorArea);

    m_diffPane = new GitDiffPane;
    m_diffPane->hide();
    connect(m_sidebar->gitPanel(), &GitPanel::showDiffRequested, m_diffPane,
            [this](const QString &relPath, const QString &staged, const QString &unstaged) {
                m_diffPane->showGitDiff(relPath, staged, unstaged);
            });
    m_workSplit->addWidget(m_diffPane);

    m_pdfPane = new PdfPreviewPane;
    connect(m_pdfPane, &PdfPreviewPane::detailsRequested, this,
            [this] { QMessageBox::information(this, tr("Dettagli compilazione"), m_latex->detailsTooltip()); });
    connect(m_pdfPane, &PdfPreviewPane::refreshSyncRequested, this, [this] { m_latex->preview()->requestDraftNow(); });
    connect(m_pdfPane, &PdfPreviewPane::invertPagesToggled, this, [this](bool on) {
        m_pdfPane->pdfView()->setInvertPages(on);
        if (m_invertPdfAction) {
            QSignalBlocker b(m_invertPdfAction);
            m_invertPdfAction->setChecked(on);
        }
        QSettings().setValue(QStringLiteral("pdf/invertPages"), on);
    });
    m_pdfPane->hide();
    m_workSplit->addWidget(m_pdfPane);
    m_workSplit->setStretchFactor(0, 1);
    m_workSplit->setStretchFactor(1, 1);
    m_workSplit->setStretchFactor(2, 1);

    m_verticalSplit = new QSplitter(Qt::Vertical);
    m_verticalSplit->setChildrenCollapsible(false);
    m_verticalSplit->addWidget(m_workSplit);

    m_bottomPanel = new BottomPanel;
    m_bottomPanel->setMinimumHeight(110);
    m_bottomPanel->hide();
    connect(m_bottomPanel, &BottomPanel::stopRunRequested, this, &MainWindow::stopExecution);
    connect(m_bottomPanel, &BottomPanel::closeRequested, this, [this] { setBottomPanelVisible(false); });
    connect(m_bottomPanel, &BottomPanel::errorLocationClicked, this,
            [this](const QString &file, int line, int col) { openFile(file, isProjectTrusted(), false, line, col); });
    m_verticalSplit->addWidget(m_bottomPanel);
    m_verticalSplit->setStretchFactor(0, 1);
    m_verticalSplit->setStretchFactor(1, 0);

    m_outerSplit->addWidget(m_verticalSplit);
    m_outerSplit->setStretchFactor(0, 0);
    m_outerSplit->setStretchFactor(1, 1);
    cl->addWidget(m_outerSplit, 1);

    m_logView = new QPlainTextEdit;
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(10000);
    m_logView->setFont(QFont(QStringLiteral("monospace"), 9));
    m_logView->setMinimumHeight(120);
    m_logView->hide();
    cl->addWidget(m_logView);

    setCentralWidget(central);

    m_errorLabel = new QLabel;
    m_errorLabel->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
    connect(m_errorLabel, &QLabel::linkActivated, this, [this](const QString &) { m_latex->handleErrorLinkClicked(); });
    statusBar()->addWidget(m_errorLabel, 1);

    m_hintLabel = new QLabel;
    m_hintLabel->hide();
    statusBar()->addPermanentWidget(m_hintLabel);

    m_onSaveButton = new QToolButton;
    m_onSaveButton->setText(tr("Aggiorna al salvataggio"));
    m_onSaveButton->setCheckable(true);
    m_onSaveButton->hide();
    connect(m_onSaveButton, &QToolButton::toggled, this, [this](bool on) {
        m_latex->preview()->setMode(on ? PreviewController::Mode::OnSave : PreviewController::Mode::Live);
        refreshStatus();
    });
    statusBar()->addPermanentWidget(m_onSaveButton);

    m_cursorStatus = new CursorStatus;
    statusBar()->addPermanentWidget(m_cursorStatus);
    connect(m_docs, &DocumentController::documentLoadCompleted, this, [this](DocumentId id) {
        if (const DocumentRecord *d = activeTab(); d && d->id == id)
            m_cursorStatus->track(m_docs, id);
    });

    m_logButton = new QToolButton;
    m_logButton->setText(tr("Log"));
    m_logButton->setCheckable(true);
    connect(m_logButton, &QToolButton::toggled, this, [this](bool on) {
        m_logView->setVisible(on);
        if (on)
            m_logView->setPlainText(m_latex->lastResult().log);
    });
    statusBar()->addPermanentWidget(m_logButton);

    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Tab), this), &QShortcut::activated, this,
            [this] { switchTabMru(false); });
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), this), &QShortcut::activated, this,
            [this] { switchTabMru(true); });
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Backtab), this), &QShortcut::activated, this,
            [this] { switchTabMru(true); });
}

void MainWindow::buildMenus()
{
    auto *file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("Nuovo foglio"), this, [this] { newUntitledTab(QStringLiteral("text")); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_N));
    file->addAction(tr("Apri file…"), this, [this] {
        const QString start = !projectDir().isEmpty() ? projectDir()
                              : (activeTab() && !activeTab()->filePath.isEmpty()
                                     ? QFileInfo(activeTab()->filePath).absolutePath()
                                     : QDir::currentPath());
        const QString p = QFileDialog::getOpenFileName(this, tr("Apri file"), start);
        if (!p.isEmpty())
            openFile(p, isProjectTrusted(), false);
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_O));
    file->addAction(tr("Apri cartella…"), this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("Apri cartella"),
                                                            projectDir().isEmpty() ? QDir::currentPath() : projectDir());
        if (!d.isEmpty())
            openFolder(d, false);
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    m_recentProjectsMenu = file->addMenu(tr("Progetti recenti"));
    file->addAction(tr("Chiudi cartella"), this, &MainWindow::closeFolder);
    file->addSeparator();
    file->addAction(tr("Salva"), this, [this] { saveTab(activeTabIndex(), false); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_S));
    file->addAction(tr("Salva con nome…"), this, [this] { saveTab(activeTabIndex(), true); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    file->addAction(tr("Salva tutto"), this, &MainWindow::saveAll);
    file->addAction(tr("Chiudi scheda"), this, [this] { closeTab(activeTabIndex()); })
        ->setShortcuts([] {
            // QKeySequence::Close su Linux contiene già Ctrl+W: un doppione renderebbe la scorciatoia ambigua.
            QList<QKeySequence> keys{QKeySequence(Qt::CTRL | Qt::Key_W)};
            for (const QKeySequence &k : QKeySequence::keyBindings(QKeySequence::Close))
                if (!keys.contains(k))
                    keys.append(k);
            return keys;
        }());
    file->addSeparator();
    file->addAction(tr("Esporta PDF…"), this, &MainWindow::exportPdf)->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    file->addAction(tr("Apri documento LaTeX di prova"), this, &MainWindow::openSampleLatexDocument);
    file->addSeparator();
    file->addAction(tr("Esci"), this, &QWidget::close)->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Q));

    auto *edit = menuBar()->addMenu(tr("&Modifica"));
    m_editMenu = new EditMenuController(
        edit,
        {[this] { return editor(); },
         [this] { return activePdfTab(); },
         [this] { return activeTab() && activeTab()->loadState == LoadState::Ready; },
         [this](bool rep) { openFindBar(rep); },
         [this] {
             if (PdfDocumentTab *pt = activePdfTab()) { pt->findNext(); return; }
             if (LatexEditor *ed = editor()) { ensureFindBar()->attachEditor(ed); m_findBar->findNext(); }
         },
         [this] {
             if (PdfDocumentTab *pt = activePdfTab()) { pt->findPrevious(); return; }
             if (LatexEditor *ed = editor()) { ensureFindBar()->attachEditor(ed); m_findBar->findPrevious(); }
         },
         [this] { openGotoLineDialog(); },
         [this] { openQuickOpen(); },
         [this] {
             showSidebarView(SidebarView::Search);
             m_sidebar->searchPanel()->focusSearchInput(editor() ? editor()->selectedText() : QString());
         },
         [this] { openLanguageSelector(); },
         [this](bool on) {
             for (DocumentId id : m_docs->allDocumentIds())
                 if (DocumentRecord *d = m_docs->record(id); d && d->editor)
                     d->editor->setAutoCloseEnabled(on);
         }},
        this);

    auto *runMenu = menuBar()->addMenu(tr("&Esegui"));
    runMenu->addAction(tr("Esegui / Compila"), this, &MainWindow::onRunOrCompile)->setShortcut(Qt::Key_F5);
    m_stopAction = runMenu->addAction(tr("Interrompi"), this, &MainWindow::stopExecution);
    m_stopAction->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F5));
    m_stopAction->setEnabled(false);
    runMenu->addAction(tr("Mostra / nascondi terminale"), this, [this] {
        if (bottomPanelVisible() && m_bottomPanel->currentView() == BottomPanel::View::Terminal)
            setBottomPanelVisible(false);
        else {
            m_bottomPanel->showView(BottomPanel::View::Terminal);
            setBottomPanelVisible(true);
        }
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_J));
    runMenu->addSeparator();
    runMenu->addAction(tr("Compilazione completa LaTeX"), this, [this] { m_latex->preview()->requestFull(); });
    runMenu->addAction(tr("Scegli documento principale LaTeX…"), this,
                       [this] { m_latex->chooseMainDocumentInteractive(activeTab()); });
    runMenu->addAction(tr("Vai al PDF (SyncTeX)"), this, [this] {
        if (LatexEditor *ed = editor()) {
            int line = 0, col = 0;
            ed->getCursorPosition(&line, &col);
            syncTexForwardAt(line + 1, col, false);
        }
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_J));

    auto *gitMenu = menuBar()->addMenu(tr("&Git"));
    gitMenu->addAction(tr("Apri pannello Git"), this, [this] { showSidebarView(SidebarView::Git); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G));
    gitMenu->addAction(tr("Aggiorna stato Git"), this, [this] { m_sidebar->gitPanel()->refreshNow(); });

    auto *view = menuBar()->addMenu(tr("&Visualizza"));
    m_sidebarAction = view->addAction(tr("Barra laterale"));
    m_sidebarAction->setCheckable(true);
    m_sidebarAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    connect(m_sidebarAction, &QAction::toggled, this, &MainWindow::setSidebarVisible);

    m_bottomPanelAction = view->addAction(tr("Pannello inferiore"));
    m_bottomPanelAction->setCheckable(true);
    connect(m_bottomPanelAction, &QAction::toggled, this, &MainWindow::setBottomPanelVisible);

    view->addSeparator();
    view->addAction(tr("Diviso (editor + anteprima)"), this, [this] { setViewMode(ViewMode::Split); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backslash));
    view->addAction(tr("Solo sorgente"), this, [this] { setViewMode(ViewMode::SourceOnly); });
    view->addAction(tr("Solo anteprima"), this, [this] { setViewMode(ViewMode::PdfOnly); });
    view->addAction(tr("Alterna sorgente / anteprima"), this, &MainWindow::toggleSingleView)->setShortcut(Qt::Key_F6);
    view->addSeparator();
    m_wordWrapAction = view->addAction(tr("A capo automatico"));
    m_wordWrapAction->setCheckable(true);
    m_wordWrapAction->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Z));
    connect(m_wordWrapAction, &QAction::toggled, this, [this](bool on) {
        if (LatexEditor *ed = editor()) {
            ed->setWordWrapEnabled(on);
            LatexEditor::setSavedWordWrapForLanguage(ed->languageId(), on);
        }
    });

    m_invertPdfAction = view->addAction(tr("Inverti pagina PDF"));
    m_invertPdfAction->setCheckable(true);
    connect(m_invertPdfAction, &QAction::toggled, this, [this](bool on) {
        m_pdfPane->setInvertPagesChecked(on);
        if (PdfDocumentTab *pt = activePdfTab())
            pt->setInvertPages(on);
        QSettings().setValue(QStringLiteral("pdf/invertPages"), on);
    });

    ThemeManager::instance().populateThemeMenu(view->addMenu(tr("Tema")));
}

void MainWindow::applyTheme()
{
    ThemeManager::instance().applyToApplication();
    m_banners->applyTheme();
    m_pdfPane->applyTheme();
    m_diffPane->applyTheme();
    m_bottomPanel->applyTheme();
    if (m_findBar)
        m_findBar->applyTheme();
    if (m_mdPane)
        m_mdPane->applyTheme();
    for (DocumentId id : m_docs->allDocumentIds())
        if (DocumentRecord *d = m_docs->record(id); d && d->editor)
            d->editor->applyTheme();
    refreshStatus();
}

void MainWindow::updateProjectMenu()
{
    m_projectMenu->clear();
    m_projectMenu->addAction(tr("Apri cartella…"), this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("Apri cartella"),
                                                            projectDir().isEmpty() ? QDir::currentPath() : projectDir());
        if (!d.isEmpty())
            openFolder(d, false);
    });
    if (!m_project->isScratch())
        m_projectMenu->addAction(tr("Chiudi cartella"), this, &MainWindow::closeFolder);

    const QStringList recents = SessionManager::recentProjects();
    if (!recents.isEmpty()) {
        m_projectMenu->addSeparator();
        for (const QString &dir : recents)
            m_projectMenu->addAction(QDir(dir).dirName() + QStringLiteral("  (") + dir + QStringLiteral(")"), this,
                                     [this, dir] { openFolder(dir, false); });
    }
    if (m_recentProjectsMenu) {
        m_recentProjectsMenu->clear();
        for (const QString &dir : recents)
            m_recentProjectsMenu->addAction(dir, this, [this, dir] { openFolder(dir, false); });
        m_recentProjectsMenu->setEnabled(!recents.isEmpty());
    }
    m_projectBtn->setText(m_project->isScratch() ? tr("Nessun progetto") : QDir(projectDir()).dirName());
}

void MainWindow::closeFolder()
{
    if (!m_project->isScratch())
        persistSession();
    m_docs->flushDrafts();
    m_runCoord->stopExecution();
    m_runCoord->shutdownAllLsp();
    m_latex->preview()->setEnabled(false);
    m_project->closeProject();
    m_sidebar->explorer()->setRootPath({});
    m_sidebar->searchPanel()->setRootPath({});
    m_sidebar->gitPanel()->setProjectContext(0, {}, false);
    m_bottomPanel->setProjectDir({});
    m_diffPane->hide();
    setSidebarVisible(false);
    updateProjectMenu();
    updateTopBar();
    updateBannersForDoc(activeTab());
    refreshStatus();
}

void MainWindow::openFolder(const QString &dirPath, bool trusted)
{
    const QFileInfo fi(dirPath);
    if (!fi.exists() || !fi.isDir())
        return;

    if (!m_project->isScratch()) {
        persistSession();
        m_docs->flushDrafts();
    }
    m_runCoord->stopExecution();
    m_runCoord->shutdownAllLsp();
    m_latex->preview()->setEnabled(false);

    const ProjectId oldProjectId = m_project->id();
    const ProjectIdentity ident = m_project->openProject(fi.absoluteFilePath(), trusted);
    const QString canon = ident.canonicalRoot;
    SessionManager::addRecentProject(canon);

    if (oldProjectId != m_project->id())
        m_docs->closeCleanDocumentsOfOtherProjects(m_project->id());

    m_sidebar->explorer()->setRootPath(canon);
    m_sidebar->searchPanel()->setRootPath(canon);
    m_sidebar->gitPanel()->setProjectContext(m_project->id(), canon, m_project->isTrusted());
    m_bottomPanel->setProjectDir(canon);
    m_diffPane->hide();
    setSidebarVisible(true);
    showSidebarView(SidebarView::Files);

    if (m_project->isTrusted()) {
        LanguageRegistry::instance().reloadUserProfiles(canon + QStringLiteral("/.lesto/languages"));
        m_runCoord->refreshCMakeTargetsAsync();
    }

    const ProjectSessionState prev = m_session->loadForProject(canon);
    if (!prev.expandedFolders.isEmpty())
        m_sidebar->explorer()->restoreExpandedPaths(prev.expandedFolders);

    bool openedAny = false;
    for (const TabSessionState &ts : prev.tabs) {
        if (!ts.filePath.isEmpty() && QFileInfo::exists(ts.filePath)) {
            openFile(ts.filePath, m_project->isTrusted(), ts.isPreview, ts.cursorLine + 1, ts.cursorCol);
            if (PdfDocumentTab *pt = activePdfTab(); pt && (ts.pdfPage > 0 || !ts.pdfFitWidth))
                pt->setInitialView(ts.pdfPage, ts.pdfZoom, ts.pdfFitWidth);
            openedAny = true;
        }
    }
    if (prev.activeTabIndex >= 0 && prev.activeTabIndex < m_tabs->count())
        m_tabs->setCurrentIndex(prev.activeTabIndex);
    if (prev.pdfFitWidth)
        m_pdfPane->pdfView()->setFitWidth();
    else if (prev.pdfZoom > 0.2)
        m_pdfPane->pdfView()->setZoomFactor(prev.pdfZoom);

    recoverDraftsIfAny(canon);

    if (!openedAny && m_tabs->count() == 0)
        newUntitledTab(QStringLiteral("text"));

    updateProjectMenu();
    updateTopBar();
    updateBannersForDoc(activeTab());
    setTrusted(m_project->isTrusted());
    enforceSmallScreenRule();
    emit projectOpened(canon);
}

LatexEditor *MainWindow::newUntitledTab(const QString &langId, bool insertTemplate)
{
    const DocumentId id = m_docs->newUntitled(m_project->id(), projectDir(), langId, insertTemplate);
    DocumentRecord *d = m_docs->record(id);
    if (d && d->editor)
        d->editor->setFocus();
    return d ? d->editor : nullptr;
}

void MainWindow::openFile(const QString &path, bool trusted, bool preview, int targetLine, int targetCol)
{
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile())
        return;

    const QString absPath = fi.absoluteFilePath();
    if (!m_project->isScratch() && trusted && !m_project->isTrusted())
        m_project->grantTrust(true);

    const DocumentId reuseId = m_tabs->findReusableDocForOpen(preview);
    const DocumentId id =
        m_docs->openFile(m_project->id(), projectDir(), absPath, projectDir(), preview, targetLine, targetCol, reuseId);
    if (id == 0)
        return;

    DocumentRecord *d = m_docs->record(id);
    const int visIdx = m_tabs->visualIndexOfDoc(id);
    if (visIdx >= 0)
        m_tabs->setCurrentIndex(visIdx);

    if (d && d->loadState == LoadState::Ready) {
        activateReadyDocument(d, false);
        if (d->editor)
            d->editor->setFocus();
        else if (d->customWidget)
            d->customWidget->setFocus();
        emit fileOpened();
    }
    m_session->schedulePersist();
}

void MainWindow::promotePreviewTab(int index)
{
    if (const DocumentId id = m_tabs->docIdAt(index); id != 0)
        m_docs->promotePreview(id);
}

void MainWindow::switchTabMru(bool reverse)
{
    const int idx = m_tabs->visualIndexOfDoc(m_session->nextMru(m_tabs->activeDocId(), reverse));
    if (idx >= 0)
        m_tabs->setCurrentIndex(idx);
}

void MainWindow::updateBannersForDoc(const DocumentRecord *d)
{
    m_banners->updateForDocument(d, m_project->isScratch(), isProjectTrusted());
}

void MainWindow::activateReadyDocument(DocumentRecord *d, bool interactiveAmbiguity)
{
    if (!d)
        return;
    updateTopBar();
    updateBannersForDoc(d);
    updateLatexVisibilityForCurrentTab();
    if (m_findBar) {
        if (d->editor)
            m_findBar->attachEditor(d->editor.data());
        else
            m_findBar->closeBar();
    }
    if (m_editMenu)
        m_editMenu->refreshEnabledState();
    if (d->loadState != LoadState::Ready || !d->editor)
        return;
    if (d->editor->isLatex()) {
        const bool allowed = d->filePath.isEmpty() || isProjectTrusted() || d->isBuiltinSample || m_project->isScratch();
        m_latex->preview()->setEnabled(allowed);
        if (allowed)
            m_latex->configureProjectForDoc(d, interactiveAmbiguity);
    } else {
        if (!isProjectTrusted() && !m_project->isScratch())
            m_latex->preview()->setEnabled(false);
        m_runCoord->ensureLspForDoc(d);
    }
}

void MainWindow::onCurrentTabChanged(int index)
{
    DocumentRecord *d = tabAt(index);
    if (!d)
        return;
    m_session->recordMru(d->id);
    activateReadyDocument(d, false);
    m_cursorStatus->track(m_docs, d->id);
    if (d->editor)
        setWindowTitle((d->filePath.isEmpty() ? tr("Senza nome %1").arg(d->id) : QFileInfo(d->filePath).fileName()) +
                       QStringLiteral(" — Lesto"));
    m_session->schedulePersist();
}

bool MainWindow::activeTabIsMarkdown() const
{
    const DocumentRecord *d = activeTab();
    return d && d->kind == DocumentKind::Text && d->editor && d->languageId == QLatin1String("markdown");
}

MarkdownPreviewPane *MainWindow::ensureMarkdownPane()
{
    if (!m_mdPane) {
        m_mdPane = new MarkdownPreviewPane;
        m_mdPane->hide();
        connect(m_mdPane, &MarkdownPreviewPane::localFileLinkClicked, this,
                [this](const QString &absPath) { openFile(absPath, isProjectTrusted(), false); });
        connect(m_mdPane, &MarkdownPreviewPane::blockedLinkClicked, this, [this](const QString &u) {
            statusBar()->showMessage(tr("Collegamento bloccato per sicurezza: %1").arg(u), 4000);
        });
        connect(m_mdPane, &MarkdownPreviewPane::scrolledToFraction, this, [this](double frac) {
            if (m_syncingMdFromPreview)
                return;
            if (LatexEditor *ed = editor(); ed && activeTabIsMarkdown()) {
                m_syncingMdFromPreview = true;
                ed->scrollToDocLine(int(std::lround(frac * qMax(0, ed->lines() - 1))));
                m_syncingMdFromPreview = false;
            }
        });
        m_workSplit->addWidget(m_mdPane);
        m_workSplit->setStretchFactor(m_workSplit->indexOf(m_mdPane), 1);
    }
    return m_mdPane;
}

void MainWindow::syncMarkdownPreviewForDoc(const DocumentRecord *d, bool immediate)
{
    if (!d || !d->editor || d->languageId != QLatin1String("markdown"))
        return;
    MarkdownPreviewPane *pane = ensureMarkdownPane();
    const QString baseDir = !d->filePath.isEmpty() ? QFileInfo(d->filePath).absolutePath() : projectDir();
    pane->setSource(d->editor->text(), baseDir, d->editor->revision(), immediate);
}

void MainWindow::updateLatexVisibilityForCurrentTab()
{
    DocumentRecord *d = activeTab();
    const bool isLatex = d && d->editor && d->editor->isLatex();
    const bool isMd = activeTabIsMarkdown();
    if (m_mdScrollConn)
        disconnect(m_mdScrollConn);

    m_onSaveButton->setVisible(isLatex);
    m_logButton->setVisible(isLatex);
    if (!isLatex) {
        m_pdfPane->hide();
        m_logView->hide();
        m_errorLabel->clear();
        m_hintLabel->hide();
    }
    if (!isMd && m_mdPane) {
        m_mdPane->clear();
        m_mdPane->hide();
    }

    if (isLatex) {
        m_editorArea->setVisible(m_viewMode != ViewMode::PdfOnly);
        m_pdfPane->setVisible(m_viewMode != ViewMode::SourceOnly);
        enforceSmallScreenRule();
    } else if (isMd) {
        MarkdownPreviewPane *pane = ensureMarkdownPane();
        m_editorArea->setVisible(m_viewMode != ViewMode::PdfOnly);
        pane->setVisible(m_viewMode != ViewMode::SourceOnly);
        LatexEditor *ed = d->editor.data();
        m_mdScrollConn = connect(ed, &LatexEditor::viewportChanged, this, [this, ed] {
            if (m_syncingMdFromPreview || !m_mdPane || !m_mdPane->isVisible() || ed != editor())
                return;
            m_mdPane->syncFromEditorScroll(ed->firstVisibleDocLine(), ed->lines());
        });
        syncMarkdownPreviewForDoc(d, true);
        enforceSmallScreenRule();
    } else {
        m_editorArea->show();
        if (m_autoClosedSidebarForLatex && !m_project->isScratch()) {
            m_autoClosedSidebarForLatex = false;
            setSidebarVisible(true);
        }
    }
}

void MainWindow::enforceSmallScreenRule()
{
    const bool previewVis =
        (m_pdfPane && m_pdfPane->isVisible()) || (m_mdPane && m_mdPane->isVisible());
    if (!previewVis || !m_editorArea->isVisible() || !sidebarVisible())
        return;
    if ((width() - m_sidebar->width()) / 2 < 440) {
        m_autoClosedSidebarForLatex = true;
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
    DocumentRecord *d = activeTab();
    const bool nonText = d && d->kind != DocumentKind::Text;
    if (nonText) {
        m_langBtn->setText(d->kind == DocumentKind::Pdf ? tr("PDF") : tr("Binario"));
        m_langBtn->setEnabled(false);
        m_runAction->setText(tr("Esegui"));
        m_runAction->setEnabled(false);
        if (m_runBtn) {
            m_runBtn->setText(m_runAction->text());
            m_runBtn->setEnabled(false);
        }
        if (m_wordWrapAction) {
            QSignalBlocker b(m_wordWrapAction);
            m_wordWrapAction->setEnabled(false);
            m_wordWrapAction->setChecked(false);
        }
        m_banners->hideToolWarning();
        return;
    }
    m_langBtn->setEnabled(true);
    m_runAction->setEnabled(true);
    if (m_runBtn)
        m_runBtn->setEnabled(true);
    if (m_wordWrapAction) {
        QSignalBlocker b(m_wordWrapAction);
        m_wordWrapAction->setEnabled(d && d->editor != nullptr);
        m_wordWrapAction->setChecked(d && d->editor && d->editor->wordWrapEnabled());
    }
    const LanguageProfile *p = LanguageRegistry::instance().findById(d ? d->languageId : QStringLiteral("text"));
    m_langBtn->setText(p ? p->label : tr("Testo semplice"));

    if (d && d->editor && d->editor->isLatex()) {
        m_runAction->setText(tr("Compila"));
        m_runAction->setToolTip(tr("Compilazione completa LaTeX (F5)"));
    } else if (m_runCoord->runController()->isRunning()) {
        m_runAction->setText(tr("In esecuzione…"));
        m_runAction->setToolTip(tr("Riavvia (F5) o interrompi (Shift+F5)"));
    } else {
        m_runAction->setText(tr("Esegui"));
        m_runAction->setToolTip(tr("Esegui il file o il bersaglio corrente (F5)"));
    }
    if (m_runBtn)
        m_runBtn->setText(m_runAction->text());
    m_banners->hideToolWarning();
}

void MainWindow::setActiveTabLanguage(const QString &langId)
{
    const DocumentId id = m_tabs->activeDocId();
    if (id == 0)
        return;
    m_docs->setLanguage(id, langId, true);
    activateReadyDocument(activeTab(), false);
    emit tabLanguageChanged(langId);
}

void MainWindow::closeTab(int index)
{
    const DocumentId id = m_tabs->docIdAt(index);
    if (id == 0)
        return;
    if (!DocumentDialogs::confirmCloseDocument(
            this, m_docs, id, m_tabs->tabText(index).remove(QRegularExpression(QStringLiteral("^● "))),
            [this](DocumentId docId) { return saveTab(m_tabs->visualIndexOfDoc(docId), false); })) {
        return;
    }
    m_docs->closeDocument(id, true);
    if (m_tabs->count() == 0)
        newUntitledTab(QStringLiteral("text"));
    m_session->schedulePersist();
}

bool MainWindow::reopenTabWithEncoding(int index, TextEncoding enc)
{
    const DocumentId id = m_tabs->docIdAt(index);
    if (id == 0)
        return false;
    const bool ok = DocumentDialogs::reopenWithEncodingInteractive(this, m_docs, id, enc, m_dialogHooks);
    DocumentRecord *d = m_docs->record(id);
    updateBannersForDoc(d);
    restoreEditorFocus();
    return ok;
}

DocumentController::SaveResult MainWindow::saveTabDirect(int index,
                                                         const QString &explicitTargetPath,
                                                         std::optional<DiskVersion> confirmedDiskOverwrite,
                                                         bool allowOverwriteNewPath)
{
    const DocumentId id = m_tabs->docIdAt(index);
    if (id == 0)
        return {false, false, false, false, false, {}, {}, tr("Scheda non valida.")};
    return m_docs->save(id, explicitTargetPath, confirmedDiskOverwrite, allowOverwriteNewPath);
}

bool MainWindow::saveTab(int index, bool saveAs)
{
    const DocumentId id = m_tabs->docIdAt(index);
    if (id == 0)
        return false;
    if (const DocumentRecord *r = m_docs->record(id); !r || r->kind != DocumentKind::Text || r->forceReadOnly)
        return false;
    QString statusMsg;
    const bool ok = DocumentDialogs::saveInteractive(this, m_docs, id, projectDir(), saveAs, m_dialogHooks, &statusMsg);
    if (!statusMsg.isEmpty())
        statusBar()->showMessage(statusMsg, 6000);
    updateBannersForDoc(m_docs->record(id));
    restoreEditorFocus();
    return ok;
}

void MainWindow::saveAll()
{
    for (int i = 0; i < m_tabs->count(); ++i)
        if (DocumentRecord *d = tabAt(i); d && d->editor && d->editor->isModified() && !d->filePath.isEmpty())
            saveTab(i, false);
}

void MainWindow::compareExternalChange(DocumentId id)
{
    QString statusMsg;
    DocumentDialogs::compareExternalChange(this, m_docs, id, m_dialogHooks, &statusMsg);
    if (!statusMsg.isEmpty())
        statusBar()->showMessage(statusMsg, 5000);
    updateBannersForDoc(m_docs->record(id));
    restoreEditorFocus();
}

void MainWindow::recoverDraftsIfAny(const QString &projectFilter, const QString &fileFilter)
{
    const int count = m_docs->recoverDrafts(projectFilter, fileFilter, m_project->id(), projectDir(),
                                            m_tabs->findReusableEmptyDocForRecovery());
    if (count > 0) {
        updateBannersForDoc(activeTab());
        statusBar()->showMessage(count == 1
                                     ? tr("Recuperata 1 bozza dalla sessione precedente.")
                                     : tr("Recuperate %1 bozze dalla sessione precedente.").arg(count),
                                 6000);
    }
}

void MainWindow::persistSession()
{
    m_session->persistNow(m_tabs->visualDocIds(), m_tabs->activeDocId(), sidebarVisible(), int(m_viewMode),
                          m_sidebar->explorer()->expandedRelativePaths(), m_pdfPane->pdfView()->currentPage(),
                          m_pdfPane->pdfView()->zoomFactor(), m_pdfPane->pdfView()->fitWidth(),
                          m_latex->currentMainRelPath());
}

void MainWindow::setSidebarVisible(bool visible)
{
    if (visible == !m_sidebar->isHidden())
        return;
    if (!visible && m_sidebar->width() > 0)
        m_lastSidebarWidth = m_sidebar->width();
    m_sidebar->setVisible(visible);
    if (visible) {
        const int total = qMax(width(), 800);
        m_outerSplit->setSizes({qBound(190, m_lastSidebarWidth, 420), qMax(400, total - m_lastSidebarWidth)});
    }
    if (m_sidebarAction) {
        QSignalBlocker b(m_sidebarAction);
        m_sidebarAction->setChecked(visible);
    }
}

void MainWindow::showSidebarView(SidebarView view)
{
    setSidebarVisible(true);
    m_sidebar->showView(static_cast<WorkspaceSidebar::View>(view));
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
    } else {
        restoreEditorFocus();
    }
    if (m_bottomPanelAction) {
        QSignalBlocker b(m_bottomPanelAction);
        m_bottomPanelAction->setChecked(visible);
    }
}

void MainWindow::restoreEditorFocus()
{
    auto doRestore = [this] {
        if (QApplication::activeModalWidget() || QApplication::activePopupWidget())
            return;
        if (!isVisible())
            return;
        activateWindow();
        raise();
        if (LatexEditor *ed = editor()) {
            ed->setFocus(Qt::OtherFocusReason);
            ed->SendScintilla(QsciScintillaBase::SCI_SETFOCUS, 1);
        } else if (PdfDocumentTab *pt = activePdfTab(); pt && pt->pdfView()) {
            pt->pdfView()->setFocus(Qt::OtherFocusReason);
        }
    };
    doRestore();
    QTimer::singleShot(0, this, doRestore);
}

FindReplaceBar *MainWindow::ensureFindBar()
{
    if (!m_findBar) {
        m_findBar = new FindReplaceBar(m_editorArea);
        connect(m_findBar, &FindReplaceBar::closed, this, &MainWindow::restoreEditorFocus);
        m_editorAreaLayout->insertWidget(0, m_findBar);
    }
    return m_findBar;
}

void MainWindow::openFindBar(bool replaceMode)
{
    if (PdfDocumentTab *pt = activePdfTab()) {
        pt->openSearchBar();
        return;
    }
    if (DocumentRecord *d = activeTab(); d && d->loadState == LoadState::Ready && d->editor)
        ensureFindBar()->openForEditor(d->editor.data(), replaceMode && !d->editor->isReadOnly());
}

void MainWindow::openGotoLineDialog()
{
    if (PdfDocumentTab *pt = activePdfTab()) {
        pt->focusPageJump();
        return;
    }
    if (DocumentRecord *d = activeTab(); d && d->loadState == LoadState::Ready && d->editor) {
        GotoLineDialog(d->editor.data(), this).exec();
        restoreEditorFocus();
    }
}

void MainWindow::openQuickOpen()
{
    const QString projDir = projectDir();
    if (projDir.isEmpty())
        return;
    if (!m_quickOpen) {
        m_quickOpen = new QuickOpenDialog(this);
        connect(m_quickOpen, &QuickOpenDialog::fileChosen, this,
                [this](const QString &p) { openFile(p, isProjectTrusted(), false); });
        connect(m_quickOpen, &QDialog::finished, this, [this](int) { restoreEditorFocus(); });
    }
    m_quickOpen->move(mapToGlobal(QPoint((width() - m_quickOpen->width()) / 2, 56)));
    m_quickOpen->openForProject(projDir);
}

void MainWindow::openLanguageSelector()
{
    if (const DocumentRecord *cur = activeTab(); cur && cur->kind != DocumentKind::Text)
        return;
    if (!m_langPopup) {
        m_langPopup = new LanguageSelectorPopup(this);
        connect(m_langPopup, &LanguageSelectorPopup::languageSelected, this, [this](const QString &id) {
            setActiveTabLanguage(id);
            restoreEditorFocus();
        });
        connect(m_langPopup, &LanguageSelectorPopup::popupClosed, this, [this] { restoreEditorFocus(); });
        connect(m_langPopup, &LanguageSelectorPopup::newScratchRequested, this, [this](const QString &id) {
            newUntitledTab(id, false);
            restoreEditorFocus();
        });
        connect(m_langPopup, &LanguageSelectorPopup::insertTemplateRequested, this, [this](const QString &langId) {
            if (DocumentRecord *d = activeTab(); d && d->editor)
                if (const LanguageProfile *p = LanguageRegistry::instance().findById(langId); p && !p->templateCode.isEmpty())
                    d->editor->setText(p->templateCode);
            restoreEditorFocus();
        });
        connect(m_langPopup, &LanguageSelectorPopup::latexEngineSelected, this, [this](const QString &eng) {
            m_latex->preview()->setEngineOverride(eng);
            if (DocumentRecord *d = activeTab(); d && d->editor && d->editor->isLatex())
                m_latex->preview()->requestDraftNow();
        });
        connect(m_langPopup, &LanguageSelectorPopup::latexMainFileChooseRequested, this,
                [this] { m_latex->chooseMainDocumentInteractive(activeTab()); });
        connect(m_langPopup, &LanguageSelectorPopup::runTargetSelected, this, [this](const QString &target) {
            if (DocumentRecord *d = activeTab()) {
                d->runTarget = target;
                m_runCoord->setSavedRunTargetFor(d->languageId, target);
                statusBar()->showMessage(tr("Bersaglio F5 impostato: %1").arg(target), 3000);
            }
        });
        connect(m_langPopup, &LanguageSelectorPopup::customRunCommandRequested, this,
                [this] { m_runCoord->promptCustomRunCommandInteractive(activeTab()); });
        connect(m_langPopup, &LanguageSelectorPopup::toolConfigured, this, [this](const QString &) { updateTopBar(); });
        connect(m_langPopup, &LanguageSelectorPopup::newJsonProfileRequested, this, [this] {
            const QString filePath = m_runCoord->createNewJsonProfileInteractive();
            if (!filePath.isEmpty())
                openFile(filePath, false, false);
        });
    }

    DocumentRecord *d = activeTab();
    LanguageSelectorContext ctx;
    ctx.currentLangId = d ? d->languageId : QStringLiteral("text");
    ctx.isEmptySheet = !d || !d->editor || d->editor->text().trimmed().isEmpty();
    ctx.isLatex = d && d->editor && d->editor->isLatex();
    ctx.latexMainFile = m_latex->currentMainRelPath();
    if (d && !ctx.isLatex) {
        ctx.runTargets = m_runCoord->runTargetsForLanguage(d->languageId);
        ctx.selectedRunTarget = d->runTarget.isEmpty() ? m_runCoord->savedRunTargetFor(d->languageId) : d->runTarget;
        if (ctx.selectedRunTarget.isEmpty() && !ctx.runTargets.isEmpty())
            ctx.selectedRunTarget = ctx.runTargets.first();
    }
    m_langPopup->openAt(m_langBtn->mapToGlobal(QPoint(0, m_langBtn->height() + 2)), ctx);
}

bool MainWindow::askProjectTrustInteractive()
{
    if (!DocumentDialogs::askProjectTrust(this, projectDir()))
        return false;
    setTrusted(true);
    return true;
}

void MainWindow::onRunOrCompile()
{
    DocumentRecord *d = activeTab();
    if (!d || !d->editor)
        return;
    if (d->editor->isLatex()) {
        if (!d->filePath.isEmpty() && !d->isBuiltinSample && !isProjectTrusted() && !m_project->isScratch() &&
            !askProjectTrustInteractive())
            return;
        // N8 (d2.sh / c3.sh): abilita e configura il target privato per fogli LaTeX scratch / senza progetto!
        if (d->filePath.isEmpty() || m_project->isScratch())
            m_latex->configureProjectForDoc(d, false);
        m_latex->preview()->requestFull();
        return;
    }
    m_runCoord->runDocument(
        d, [this] { return askProjectTrustInteractive(); }, [this] { return saveTab(activeTabIndex(), false); });
}

void MainWindow::setTrusted(bool trusted)
{
    if (trusted && !m_project->isScratch())
        m_project->grantTrust(true);
    const bool isTrusted = isProjectTrusted();
    const DocumentRecord *cur = activeTab();
    const bool sampleOrScratchLatex =
        cur && cur->editor && cur->editor->isLatex() &&
        (cur->isBuiltinSample || cur->filePath.isEmpty() || m_project->isScratch());
    m_latex->preview()->setEnabled(isTrusted || sampleOrScratchLatex);
    m_banners->setTrustBannerVisible(!m_project->isScratch() && !isTrusted && !(cur && cur->isBuiltinSample));
    if (isTrusted && !m_project->isScratch()) {
        const QString dir = m_project->canonicalRoot();
        m_sidebar->gitPanel()->setProjectContext(m_project->id(), dir, true);
        LanguageRegistry::instance().reloadUserProfiles(dir + QStringLiteral("/.lesto/languages"));
        m_runCoord->refreshCMakeTargetsAsync();
        if (DocumentRecord *d = activeTab(); d && d->loadState == LoadState::Ready && d->editor && d->editor->isLatex())
            m_latex->configureProjectForDoc(d, false);
    }
    refreshStatus();
}

void MainWindow::openSampleLatexDocument()
{
    const QString samplePath = LatexCoordinator::ensureSampleFilesPrepared();
    const bool hadProject = !m_project->isScratch();
    openFile(samplePath, !hadProject, false);
    if (DocumentRecord *d = activeTab(); d && d->filePath == samplePath) {
        d->isBuiltinSample = true;
        if (hadProject && !isProjectTrusted()) {
            m_banners->setTrustBannerVisible(false);
            m_latex->preview()->setEnabled(true);
            if (d->loadState == LoadState::Ready)
                m_latex->configureProjectForDoc(d, false);
        }
    }
}

void MainWindow::refreshStatus()
{
    const LatexStatusView st = m_latex->statusSummary();
    m_pdfPane->setStatusChip(st.chipText, st.chipColor);
    m_pdfPane->setInfoText(st.pdfInfoText);
    m_pdfPane->setSyncStaleVisible(st.syncTexStale);
    m_onSaveButton->setChecked(m_latex->preview()->mode() == PreviewController::Mode::OnSave);
}

void MainWindow::setViewMode(ViewMode mode)
{
    m_viewMode = mode;
    DocumentRecord *d = activeTab();
    const bool isLatex = d && d->editor && d->editor->isLatex();
    const bool isMd = activeTabIsMarkdown();
    const bool hasSidePreview = isLatex || isMd;
    QWidget *previewWidget = isLatex ? static_cast<QWidget *>(m_pdfPane)
                                     : (isMd ? static_cast<QWidget *>(ensureMarkdownPane()) : nullptr);
    if (isLatex && m_mdPane)
        m_mdPane->hide();
    if (isMd)
        m_pdfPane->hide();

    if (mode == ViewMode::Split) {
        m_editorArea->show();
        if (previewWidget) {
            previewWidget->show();
            const int half = qMax(width() / 2, 400);
            QList<int> sizes(m_workSplit->count(), 0);
            sizes[0] = half;
            if (m_diffPane->isVisible() && m_workSplit->indexOf(m_diffPane) >= 0)
                sizes[m_workSplit->indexOf(m_diffPane)] = 260;
            const int pIdx = m_workSplit->indexOf(previewWidget);
            if (pIdx >= 0)
                sizes[pIdx] = half;
            m_workSplit->setSizes(sizes);
        }
    } else if (mode == ViewMode::SourceOnly || !hasSidePreview) {
        m_viewMode = ViewMode::SourceOnly;
        m_editorArea->show();
        if (previewWidget)
            previewWidget->hide();
    } else {
        m_editorArea->hide();
        if (previewWidget)
            previewWidget->show();
    }
    enforceSmallScreenRule();
}

void MainWindow::toggleSingleView()
{
    setViewMode(m_viewMode == ViewMode::SourceOnly ? ViewMode::PdfOnly : ViewMode::SourceOnly);
}

bool MainWindow::sidebarVisible() const { return !m_sidebar->isHidden(); }
bool MainWindow::bottomPanelVisible() const { return m_bottomPanel && m_bottomPanel->isVisible(); }
void MainWindow::toggleBottomPanel() { setBottomPanelVisible(!bottomPanelVisible()); }
void MainWindow::stopExecution() { m_runCoord->stopExecution(); }
int MainWindow::tabCount() const { return m_tabs ? m_tabs->count() : 0; }
int MainWindow::activeTabIndex() const { return m_tabs ? m_tabs->currentIndex() : -1; }
EditorTab *MainWindow::activeTab() { return m_docs->record(m_tabs->activeDocId()); }
const EditorTab *MainWindow::activeTab() const { return m_docs->record(m_tabs->activeDocId()); }
EditorTab *MainWindow::tabAt(int index) { return m_docs->record(m_tabs->docIdAt(index)); }
LatexEditor *MainWindow::editor() const { return activeTab() ? activeTab()->editor.data() : nullptr; }
PdfDocumentTab *MainWindow::activePdfTab() const { return activeTab() ? qobject_cast<PdfDocumentTab *>(activeTab()->customWidget.data()) : nullptr; }
bool MainWindow::fileLoaded() const { return activeTab() && !activeTab()->filePath.isEmpty() && activeTab()->loadState == LoadState::Ready; }
PdfView *MainWindow::pdfView() const { return m_pdfPane->pdfView(); }
FileExplorer *MainWindow::fileExplorer() const { return m_sidebar->explorer(); }
SearchPanel *MainWindow::searchPanel() const { return m_sidebar->searchPanel(); }
GitPanel *MainWindow::gitPanel() const { return m_sidebar->gitPanel(); }
DiffView *MainWindow::gitDiffView() const { return m_diffPane->diffView(); }
PreviewController *MainWindow::preview() const { return m_latex->preview(); }
RunController *MainWindow::runController() const { return m_runCoord->runController(); }
LspManager *MainWindow::lspManager() const { return m_runCoord->lspManager(); }
SyncTexRunner *MainWindow::syncTex() const { return m_latex->syncTex(); }
const CompileResult &MainWindow::lastResult() const { return m_latex->lastResult(); }
double MainWindow::lastPreviewMs() const { return m_latex->lastVisibleMs(); }
quint64 MainWindow::lastShownRevision() const { return m_latex->lastShownRevision(); }
QString MainWindow::currentLatexMainRelPath() const { return m_latex->currentMainRelPath(); }
bool MainWindow::isSyncTexMapStale() const { return m_latex->isSyncTexMapStale(); }
QString MainWindow::statusText() const { return m_pdfPane->statusText(); }
QString MainWindow::errorText() const { return m_errorLabel->text(); }
QString MainWindow::gitButtonText() const { return m_gitBtn ? m_gitBtn->text() : QString(); }
void MainWindow::setAutoSaveBeforeRunForTest(bool on) { m_runCoord->setAutoSaveBeforeRunForTest(on); }
void MainWindow::setSaveAsHooksForTest(std::function<QString(const QString &)> pickPath,
                                       std::function<bool(const QString &)> confirmOverwrite)
{ m_dialogHooks.saveAsPick = std::move(pickPath); m_dialogHooks.saveAsConfirmOverwrite = std::move(confirmOverwrite); }
void MainWindow::setEncodingDiscardConfirmHookForTest(std::function<bool()> confirm) { m_dialogHooks.confirmEncodingDiscard = std::move(confirm); }
void MainWindow::setConflictActionHookForTest(std::function<int(const QString &, const QString &)> hook) { m_dialogHooks.conflictAction = std::move(hook); }
void MainWindow::setSimulatedDelay(int ms) { m_latex->setSimulatedDelay(ms); }
void MainWindow::setExportPathForTest(const QString &path) { m_latex->setExportPathForTest(path); }
void MainWindow::exportPdf() { m_latex->exportPdf(); }
void MainWindow::syncTexForwardAt(int line1Based, int col0Based, bool isAutomatic) { m_latex->syncTexForwardAt(line1Based, col0Based, isAutomatic); }
void MainWindow::syncTexInverseAt(int page1Based, double xPt, double yPt) { m_latex->syncTexInverseAt(page1Based, xPt, yPt); }
void MainWindow::setRememberedLatexMain(const QString &chapterRelPath, const QString &mainRelPath) { m_latex->setRememberedMain(chapterRelPath, mainRelPath); }

void MainWindow::closeEvent(QCloseEvent *e)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        const DocumentId id = m_tabs->docIdAt(i);
        DocumentRecord *d = m_docs->record(id);
        if (!d || !d->editor || !d->editor->isModified())
            continue;
        m_tabs->setCurrentIndex(i);
        if (!DocumentDialogs::confirmCloseDocument(
                this, m_docs, id, m_tabs->tabText(i),
                [this](DocumentId docId) { return saveTab(m_tabs->visualIndexOfDoc(docId), false); }, true)) {
            e->ignore();
            return;
        }
        if (d->editor && d->editor->isModified())
            SessionManager::removeDraft(m_instanceId, d->draftId);
    }
    persistSession();
    LatexEditor::flushSavedWordWrapPreferences();
    m_runCoord->stopExecution();
    m_runCoord->shutdownAllLsp();
    m_latex->preview()->setEnabled(false);
    SessionManager::unregisterInstance(m_instanceId);
    e->accept();
}
