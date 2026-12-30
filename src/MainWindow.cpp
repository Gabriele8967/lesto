#include "MainWindow.h"

#include "BottomPanel.h"
#include "CursorStatus.h"
#include "DiffView.h"
#include "EditorTabStrip.h"
#include "FileExplorer.h"
#include "FindReplaceBar.h"
#include "FocusCoordinator.h"
#include "FormulaLibrary.h"
#include "GitPanel.h"
#include "Icons.h"
#include "LanguageProfile.h"
#include "LatexCoordinator.h"
#include "SpellChecker.h"
#include "LatexContext.h"
#include "LatexEditor.h"
#include "LspClient.h"
#include "MarkdownCoordinator.h"
#include "MarkdownPreviewPane.h"
#include "NotificationBanners.h"
#include "PdfDocumentTab.h"
#include "PdfPreviewPane.h"
#include "PdfView.h"
#include "RunController.h"
#include "SearchPanel.h"
#include "SessionCoordinator.h"
#include "SessionManager.h"
#include "SyncTex.h"
#include "TerminalWidget.h"
#include "ThemeManager.h"
#include "WordWrapCoordinator.h"
#include "WorkspaceRunCoordinator.h"
#include "WorkspaceSidebar.h"

#include <QSettings>
#include <QLocale>
#include <QScopeGuard>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QResizeEvent>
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
    m_markdown = new MarkdownCoordinator(
        m_workSplit, [this] { return activeTab(); }, [this] { return projectDir(); }, this);
    m_pdf = new PdfCoordinator(
        {this, m_workSplit, m_tabs, m_editorArea, m_pdfPane, m_diffPane, m_sidebar, m_previewModeButton, m_logButton,
         m_logView, m_errorLabel, m_hintLabel, m_markdown, m_latex, m_project},
        {[this] { return activeTab(); }, [this] { return sidebarVisible(); },
         [this](bool v) { setSidebarVisible(v); }, [this] { m_session->schedulePersist(); }},
        this);
    m_wordWrap = new WordWrapCoordinator([this] { return editor(); }, this);
    m_focus = new FocusCoordinator(
        this, m_editorArea, m_editorAreaLayout,
        {[this] { return activeTab(); }, [this] { return projectDir(); }, [this] { return isProjectTrusted(); },
         [this](const QString &p, bool tr, bool prev) { openFile(p, tr, prev); },
         [this](const QString &langId) { setActiveTabLanguage(langId); },
         [this](const QString &langId, bool tpl) { newUntitledTab(langId, tpl); },
         [this] { updateTopBar(); },
         [this](const QString &msg, int ms) { statusBar()->showMessage(msg, ms); }, m_latex, m_runCoord},
        this);

    m_pdf->wirePdfPane();
    buildPreviewModeMenu();
    buildMenus();
    wireCoordinators();

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](bool) { applyTheme(); });
    applyTheme();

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
            connect(d->editor, &LatexEditor::formulaPaletteRequested, m_focus, &FocusCoordinator::openFormulaPalette);
            connect(d->editor, &LatexEditor::compileRequested, m_runAction, &QAction::trigger);
            connect(d->editor, &LatexEditor::packageNeeded, this, [this, id](const QString &package) {
                m_latex->ensureMainPackage(m_docs->record(id), package);
            });
            connect(d->editor, &LatexEditor::notice, this, [this](const QString &t) { statusBar()->showMessage(t, 8000); });
            m_runCoord->wireEditorLspSignals(d, [this](int line, int col) { syncTexForwardAt(line, col, false); });
        } else if (auto *pdfTab = PdfCoordinator::pdfTabOf(d)) {
            m_pdf->wirePdfTab(pdfTab);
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
                m_runCoord->cancelPendingLspChange(id);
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

    connect(m_docs, &DocumentController::documentFormatChanged, this, [this](DocumentId id) {
        if (id == m_tabs->activeDocId() && m_cursorStatus)
            m_cursorStatus->refresh();
    });

    connect(m_docs, &DocumentController::documentRenamed, this,
            [this](DocumentId id, const QString &oldPath, const QString &newPath) {
                DocumentRecord *d = m_docs->record(id);
                if (!d)
                    return;
                const QString oldOwnerDir = d->ownerProjectDir;
                // Aggiorna proprietà rispetto al progetto attivo se il file è stato salvato/spostato altrove (#20)
                if (!newPath.isEmpty() && !m_project->isScratch()) {
                    if (ProjectContext::isPathInsideDir(newPath, projectDir())) {
                        d->ownerProjectId = m_project->id();
                        d->ownerProjectDir = projectDir();
                    } else {
                        d->ownerProjectId = 0;
                        d->ownerProjectDir = ProjectContext::canonicalizeDir(QFileInfo(newPath).absolutePath());
                    }
                } else if (!newPath.isEmpty()) {
                    d->ownerProjectId = 0;
                    d->ownerProjectDir = ProjectContext::canonicalizeDir(QFileInfo(newPath).absolutePath());
                }
                if (oldPath != newPath && d->editor) {
                    if (d->editor->isLatex()) {
                        if (id == m_tabs->activeDocId())
                            m_latex->configureProjectForDoc(d, false);
                    } else {
                        // #13: chiude il vecchio URI usando la VECCHIA directory proprietaria!
                        if (!oldPath.isEmpty())
                            m_runCoord->notifyLspDidClose(oldPath, d->languageId, oldOwnerDir);
                        m_runCoord->ensureLspForDoc(d);
                    }
                }
            });

    // Non rubare il fuoco all'utente se sposta il focus in un altro pannello mentre un file sta caricando!
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
        if (!now || m_focusOnReady.isEmpty())
            return;
        const bool inOtherPanel =
            (m_bottomPanel && m_bottomPanel->isAncestorOf(now)) ||
            (m_sidebar && m_sidebar->isAncestorOf(now)) ||
            (m_focus && m_focus->findReplaceBar() && m_focus->findReplaceBar()->isAncestorOf(now));
        if (inOtherPanel)
            m_focusOnReady.clear();
    });

    connect(m_docs, &DocumentController::documentEdited, this, [this](DocumentId id, quint64 rev) {
        DocumentRecord *rec = m_docs->record(id);
        if (!rec || !rec->editor || id != m_tabs->activeDocId() || rec->loadState != LoadState::Ready)
            return;
        if (rec->editor->isLatex()) {
            m_latex->notifyActiveSourceEdited(rec);
        } else if (MarkdownCoordinator::isMarkdown(rec)) {
            m_markdown->syncForDoc(rec, false);
        } else {
            m_runCoord->scheduleLspDidChange(id, rev);
        }
    });

    connect(m_docs, &DocumentController::documentReady, this, [this](DocumentId id, int, int) {
        DocumentRecord *d = m_docs->record(id);
        const bool wantFocus = m_focusOnReady.take(id);
        if (!d)
            return;
        m_tabs->updateDocumentTitle(id);
        if (id == m_tabs->activeDocId()) {
            activateReadyDocument(d, false);
            if (wantFocus && d->editor)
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

    connect(m_docs, &DocumentController::documentSaved, this, [this](DocumentId id, const QString &savedPath) {
        DocumentRecord *d = m_docs->record(id);
        if (!d)
            return;
        m_tabs->updateDocumentTitle(id);
        if (id == m_tabs->activeDocId()) {
            updateBannersForDoc(d);
            updateTopBar();
        }
        if (savedPath == FormulaLibrary::userFilePath())
            FormulaLibrary::instance().reload();
        if (d->editor && d->editor->isLatex()) {
            // #20: notifica salvataggio SOLO se il documento è attendibile e appartiene al target LaTeX corrente!
            const QString targetProj = m_latex->preview()->projectDir();
            const bool inCurrentTarget =
                !targetProj.isEmpty() && !savedPath.isEmpty() && ProjectContext::isPathInsideDir(savedPath, targetProj);
            if (m_latex->isDocTrustedForCompile(d) && inCurrentTarget)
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
        m_errorLabel->setToolTip(html);
    });
    connect(m_pdf, &PdfCoordinator::viewChanged, this, [this] {
        m_previewAction->setVisible(m_pdf->hasSidePreview());
        m_previewAction->setChecked(m_pdf->viewMode() != ViewMode::SourceOnly);
    });
    connect(m_latex, &LatexCoordinator::slowCompilesDetected, this, [this](bool slow, int debounceMs) {
        m_hintLabel->setText(
            slow ? tr("Compilazioni lente: attesa %1 ms — scegli «Solo quando premo Ricompila» se preferisci").arg(debounceMs)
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
                openFile(absPath, false, false, line1Based, col0Based);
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
                openFile(absPath, false, false, line1Based, col0Based);
            });

    connect(m_markdown, &MarkdownCoordinator::openLocalFileRequested, this,
            [this](const QString &absPath) { openFile(absPath, false, false); });
    connect(m_markdown, &MarkdownCoordinator::blockedLinkClicked, this, [this](const QString &u) {
        statusBar()->showMessage(tr("Collegamento bloccato per sicurezza: %1").arg(u), 4000);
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
    top->setIconSize(QSize(16, 16));

    m_sidebarBtn = new QToolButton;
    m_sidebarBtn->setCheckable(true);
    m_sidebarBtn->setChecked(false);
    m_sidebarBtn->setToolTip(tr("Mostra / nascondi barra laterale (Ctrl+B)"));
    m_sidebarBtn->setAccessibleName(tr("Mostra / nascondi barra laterale"));
    Icons::bind(m_sidebarBtn, Icons::Id::Sidebar, Icons::Tone::Normal);
    connect(m_sidebarBtn, &QToolButton::toggled, this, &MainWindow::setSidebarVisible);
    top->addWidget(m_sidebarBtn);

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
    connect(m_langBtn, &QToolButton::clicked, this, [this] { m_focus->openLanguageSelector(m_langBtn); });
    top->addWidget(m_langBtn);

    m_runAction = new QAction(tr("Esegui"), this);
    m_runAction->setShortcut(Qt::Key_F5);
    connect(m_runAction, &QAction::triggered, this, &MainWindow::onRunOrCompile);
    top->addAction(m_runAction);
    if (auto *b = qobject_cast<QToolButton *>(top->widgetForAction(m_runAction))) {
        m_runBtn = b;
        m_runBtn->setProperty("primary", true);
    }

    m_previewAction = new QAction(tr("Anteprima"), this);
    m_previewAction->setCheckable(true);
    m_previewAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backslash));
    m_previewAction->setToolTip(tr("Mostra o nascondi l'anteprima accanto al testo (Ctrl+\\)"));
    connect(m_previewAction, &QAction::triggered, this, [this] { m_pdf->togglePreview(); });
    top->addAction(m_previewAction);

    m_savePdfAction = new QAction(tr("Salva PDF"), this);
    m_savePdfAction->setToolTip(tr("Compila e salva il PDF nella stessa cartella del file LaTeX"));
    m_savePdfAction->setVisible(false);
    connect(m_savePdfAction, &QAction::triggered, this, [this] { m_latex->savePdfBesideSource(); });
    top->addAction(m_savePdfAction);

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
    connect(m_banners, &NotificationBanners::configureToolRequested, this,
            [this] { m_focus->openToolConfigForActiveDoc(); });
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
            [this](const QString &p) { openFile(p, false, true); });
    connect(m_sidebar->explorer(), &FileExplorer::fileDoubleClicked, this,
            [this](const QString &p) { openFile(p, false, false); });
    connect(m_sidebar->explorer(), &FileExplorer::fileCreated, this,
            [this](const QString &p) { openFile(p, false, false); });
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
            [this](const QString &p, int line, int col) { openFile(p, false, false, line, col); });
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
    connect(m_tabs, &EditorTabStrip::newTabRequested, this, [this] { newUntitledTab(QStringLiteral("text")); });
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
            [this](const QString &file, int line, int col) { openFile(file, false, false, line, col); });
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
    // Un messaggio lungo viene tagliato (testo intero nel suggerimento): non deve allargare la finestra.
    m_errorLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    connect(m_errorLabel, &QLabel::linkActivated, this, [this](const QString &) { m_latex->handleErrorLinkClicked(); });
    statusBar()->addWidget(m_errorLabel, 1);

    m_hintLabel = new QLabel;
    m_hintLabel->hide();
    statusBar()->addPermanentWidget(m_hintLabel);

    m_previewModeButton = new QToolButton;
    m_previewModeButton->setProperty("dropdown", true);
    m_previewModeButton->setPopupMode(QToolButton::InstantPopup);
    m_previewModeButton->setToolTip(tr("Quando aggiornare il PDF"));
    m_previewModeButton->setMenu(new QMenu(m_previewModeButton));
    m_previewModeButton->hide();
    statusBar()->addPermanentWidget(m_previewModeButton);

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

// Tre modi di aggiornare il PDF; predefinito: solo quando l'utente preme Ricompila.
void MainWindow::buildPreviewModeMenu()
{
    using Mode = PreviewController::Mode;
    auto *group = new QActionGroup(this);
    const QList<QPair<Mode, QString>> modes{{Mode::Manual, tr("Solo quando premo Ricompila (F5)")},
                                            {Mode::OnSave, tr("Quando salvo")},
                                            {Mode::Live, tr("Mentre scrivo")}};
    for (const auto &[mode, label] : modes) {
        QAction *a = m_previewModeButton->menu()->addAction(label);
        a->setCheckable(true);
        group->addAction(a);
        const Mode m = mode;
        const auto showChoice = [this, m] {
            m_previewModeButton->setText(m == Mode::Manual   ? tr("PDF: a richiesta")
                                         : m == Mode::OnSave ? tr("PDF: al salvataggio")
                                                             : tr("PDF: mentre scrivo"));
        };
        if (m_latex->preview()->mode() == m) {
            a->setChecked(true);
            showChoice();
        }
        connect(a, &QAction::triggered, this, [this, m, showChoice] {
            m_latex->setPreviewMode(m);
            showChoice();
            refreshStatus();
        });
    }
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
            openFile(p, false, false);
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
         [this] { m_focus->findNext(); },
         [this] { m_focus->findPrevious(); },
         [this] { openGotoLineDialog(); },
         [this] { m_focus->openQuickOpen(); },
         [this] {
             showSidebarView(SidebarView::Search);
             m_sidebar->searchPanel()->focusSearchInput(editor() ? editor()->selectedText() : QString());
         },
         [this] { m_focus->openLanguageSelector(m_langBtn); },
         [this](bool on) {
             for (DocumentId id : m_docs->allDocumentIds())
                 if (DocumentRecord *d = m_docs->record(id); d && d->editor)
                     d->editor->setAutoCloseEnabled(on);
         }},
        this);

    edit->addSeparator();
    edit->addAction(tr("Inserisci formula…"), this, [this] { m_focus->openFormulaPalette(); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
    edit->addAction(tr("Conta le parole"), this, [this] {
        const LatexEditor *ed = editor();
        if (!ed)
            return;
        const bool selection = ed->hasSelectedText();
        const auto n = LatexContext::countWords(selection ? ed->selectedText() : ed->text());
        const QLocale loc;
        statusBar()->showMessage((selection ? tr("Selezione: ") : QString()) +
                                     tr("%1 parole · %2 caratteri · %3 formule")
                                         .arg(loc.toString(n.words), loc.toString(n.characters), loc.toString(n.formulas)),
                                 15000);
    });
    m_spellAction = edit->addAction(tr("Controllo ortografico"));
    m_spellAction->setCheckable(true);
    m_spellAction->setChecked(QSettings().value(QStringLiteral("editor/spelling"), true).toBool());
    connect(m_spellAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("editor/spelling"), on);
        for (DocumentId id : m_docs->allDocumentIds())
            if (DocumentRecord *d = m_docs->record(id); d && d->editor && d->editor->isLatex())
                d->editor->spelling()->setEnabled(on);
    });

    auto *runMenu = menuBar()->addMenu(tr("&Esegui"));
    // Una sola azione per F5 (pulsante e menu): due azioni con la stessa scorciatoia rendono F5 ambiguo e Qt non ne esegue nessuna.
    runMenu->addAction(m_runAction);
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
    // Stessa azione del pulsante in alto: due azioni con la stessa scorciatoia la renderebbero ambigua.
    view->addAction(m_previewAction);
    view->addAction(tr("Diviso (editor + anteprima)"), this, [this] { setViewMode(ViewMode::Split); });
    view->addAction(tr("Solo sorgente"), this, [this] { setViewMode(ViewMode::SourceOnly); });
    view->addAction(tr("Solo anteprima"), this, [this] { setViewMode(ViewMode::PdfOnly); });
    view->addAction(tr("Alterna sorgente / anteprima"), this, [this] { m_pdf->toggleSingleView(); })
        ->setShortcut(Qt::Key_F6);
    view->addSeparator();
    m_wordWrap->attachMenuAction(view);
    m_pdf->attachInvertAction(view);

    ThemeManager::instance().populateThemeMenu(view->addMenu(tr("Tema")));
}

void MainWindow::applyTheme()
{
    ThemeManager::instance().applyToApplication();
    m_banners->applyTheme();
    m_pdfPane->applyTheme();
    m_diffPane->applyTheme();
    m_bottomPanel->applyTheme();
    m_focus->applyTheme();
    m_markdown->applyTheme();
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
    QVector<QPair<TabSessionState, DocumentId>> reopenedTabs;
    for (const TabSessionState &ts : prev.tabs) {
        if (!ts.filePath.isEmpty() && QFileInfo::exists(ts.filePath)) {
            openFile(ts.filePath, false, ts.isPreview, ts.cursorLine + 1, ts.cursorCol);
            const DocumentId openedId = m_tabs->activeDocId();
            m_pdf->restorePdfTabInitialView(activePdfTab(), ts.pdfPage, ts.pdfZoom, ts.pdfFitWidth);
            reopenedTabs.push_back({ts, openedId});
            openedAny = true;
        }
    }
    // #25: risolve la scheda attiva fra gli ID effettivamente riaperti di questo progetto (mai indice assoluto
    // nella tab strip, che potrebbe avere davanti una scheda sporca trattenuta dal progetto precedente!).
    DocumentId targetActiveId = 0;
    if (!prev.activeTabPath.isEmpty()) {
        const QString targetCanon = m_docs->canonicalizePath(prev.activeTabPath);
        for (const auto &entry : reopenedTabs) {
            if (m_docs->canonicalizePath(entry.first.filePath) == targetCanon) {
                targetActiveId = entry.second;
                break;
            }
        }
    }
    if (targetActiveId == 0 && !prev.activeTabDraftId.isEmpty()) {
        for (const auto &entry : reopenedTabs) {
            if (entry.first.draftId == prev.activeTabDraftId) {
                targetActiveId = entry.second;
                break;
            }
        }
    }
    if (targetActiveId == 0 && prev.activeTabIndex >= 0 && prev.activeTabIndex < reopenedTabs.size())
        targetActiveId = reopenedTabs[prev.activeTabIndex].second;
    if (targetActiveId != 0) {
        if (const int visIdx = m_tabs->visualIndexOfDoc(targetActiveId); visIdx >= 0)
            m_tabs->setCurrentIndex(visIdx);
    }
    m_pdf->restoreLatexPaneView(prev.pdfFitWidth, prev.pdfZoom);

    recoverDraftsIfAny(canon);

    if (!openedAny && m_tabs->count() == 0)
        newUntitledTab(QStringLiteral("text"));

    updateProjectMenu();
    updateTopBar();
    updateBannersForDoc(activeTab());
    setTrusted(m_project->isTrusted(), false);
    m_pdf->enforceSmallScreenRule();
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
    const QString canonPath = m_docs->canonicalizePath(absPath);
    const bool insideActiveProject =
        !m_project->isScratch() && ProjectContext::isPathInsideDir(canonPath, projectDir());
    if (insideActiveProject && trusted && !m_project->isTrusted())
        m_project->grantTrust(true);

    // Determina il proprietario REALE dal percorso canonico: un file esterno al progetto attivo
    // (es. aperto da un link Markdown) NON riceve l'ID del progetto attivo né viene inviato al suo LSP!
    const ProjectId ownerId = insideActiveProject ? m_project->id() : 0;
    const QString ownerDir =
        insideActiveProject ? projectDir() : ProjectContext::canonicalizeDir(fi.absolutePath());

    const DocumentId reuseId = m_tabs->findReusableDocForOpen(preview);
    QWidget *fw = QApplication::focusWidget();
    const bool userInOtherPanel =
        fw && ((m_bottomPanel && m_bottomPanel->isAncestorOf(fw)) ||
               (m_focus && m_focus->findReplaceBar() && m_focus->findReplaceBar()->isAncestorOf(fw)));
    const DocumentId id =
        m_docs->openFile(ownerId, ownerDir, absPath, insideActiveProject ? projectDir() : ownerDir, preview,
                         targetLine, targetCol, reuseId);
    if (id == 0)
        return;

    DocumentRecord *d = m_docs->record(id);
    if (d && !insideActiveProject && trusted)
        d->explicitFileTrusted = true;
    if (d && d->loadState == LoadState::Loading)
        m_focusOnReady.insert(id, !userInOtherPanel);
    const int visIdx = m_tabs->visualIndexOfDoc(id);
    if (visIdx >= 0)
        m_tabs->setCurrentIndex(visIdx);

    if (d && d->loadState == LoadState::Ready) {
        activateReadyDocument(d, false);
        if (!userInOtherPanel) {
            if (d->editor)
                d->editor->setFocus();
            else if (d->customWidget)
                d->customWidget->setFocus();
        }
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
    m_pdf->updateVisibilityForCurrentTab();
    m_focus->syncFindBarForDocument(d);
    // Dopo la configurazione del progetto LaTeX qui sotto: da lì dipende la cartella dei percorsi.
    const auto latexHelpers = qScopeGuard([this, d] {
        if (d->editor && d->editor->isLatex()) {
            d->editor->setBaseDir(m_latex->baseDirFor(d));
            d->editor->spelling()->setEnabled(m_spellAction->isChecked());
        }
        m_sidebar->outline()->setEditor(d->editor);
    });
    if (m_editMenu)
        m_editMenu->refreshEnabledState();
    if (d->loadState != LoadState::Ready || !d->editor)
        return;
    if (d->editor->isLatex()) {
        const bool allowed = m_latex->isDocTrustedForCompile(d);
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

void MainWindow::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    if (m_pdf)
        m_pdf->enforceSmallScreenRule();
}

void MainWindow::updateTopBar()
{
    DocumentRecord *d = activeTab();
    m_wordWrap->syncForDocument(d);
    const bool nonText = d && d->kind != DocumentKind::Text;
    if (nonText) {
        m_langBtn->setText(d->kind == DocumentKind::Pdf     ? tr("PDF")
                           : d->kind == DocumentKind::Image ? tr("Immagine")
                                                            : tr("Binario"));
        m_langBtn->setEnabled(false);
        m_runAction->setText(tr("Esegui"));
        m_runAction->setEnabled(false);
        if (m_runBtn) {
            m_runBtn->setText(m_runAction->text());
            m_runBtn->setEnabled(false);
        }
        if (m_savePdfAction)
            m_savePdfAction->setVisible(false);
        m_banners->hideToolWarning();
        return;
    }
    m_langBtn->setEnabled(true);
    m_runAction->setEnabled(true);
    if (m_runBtn)
        m_runBtn->setEnabled(true);
    const LanguageProfile *p = LanguageRegistry::instance().findById(d ? d->languageId : QStringLiteral("text"));
    m_langBtn->setText(p ? p->label : tr("Testo semplice"));

    const bool isLatexDoc = d && d->editor && d->editor->isLatex();
    if (m_savePdfAction)
        m_savePdfAction->setVisible(isLatexDoc);

    if (isLatexDoc) {
        m_runAction->setText(tr("Ricompila"));
        m_runAction->setToolTip(tr("Ricompila il PDF adesso (F5)"));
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
    if (id == 0) {
        QWidget *w = m_tabs->widget(index);
        if (w && w == m_pdfPane && m_pdf) {
            m_pdf->setPdfAsTab(false);
            m_pdf->setPreviewShownByUser(false);
        } else if (w && m_markdown && w == m_markdown->pane() && m_pdf) {
            m_pdf->setMarkdownAsTab(false);
            m_pdf->setPreviewShownByUser(false);
        }
        return;
    }
    if (!DocumentDialogs::confirmCloseDocument(
            this, m_docs, id, m_tabs->tabText(index).remove(QRegularExpression(QStringLiteral("^● "))),
            [this](DocumentId docId) { return saveTab(m_tabs->visualIndexOfDoc(docId), false); })) {
        return;
    }
    m_docs->closeDocument(id, true);
    if (m_tabs->visualDocIds().isEmpty())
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
    m_session->persistNow(m_tabs->visualDocIds(), m_tabs->activeDocId(), sidebarVisible(), int(m_pdf->viewMode()),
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
    if (m_sidebarBtn) {
        QSignalBlocker b(m_sidebarBtn);
        m_sidebarBtn->setChecked(visible);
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

void MainWindow::restoreEditorFocus() { m_focus->restoreEditorFocus(); }
void MainWindow::openFindBar(bool replaceMode) { m_focus->openFindBar(replaceMode); }
void MainWindow::openGotoLineDialog() { m_focus->openGotoLineDialog(); }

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
    if (!d) {
        if (m_pdf && m_pdf->isPdfAsTab() && m_tabs->currentWidget() == m_pdfPane && m_latex &&
            m_latex->preview()->isEnabled()) {
            m_latex->preview()->requestFull();
        }
        return;
    }
    if (!d->editor)
        return;
    if (d->editor->isLatex()) {
        if (!m_latex->isDocTrustedForCompile(d)) {
            const QString trustDir =
                !d->ownerProjectDir.isEmpty()
                    ? d->ownerProjectDir
                    : ProjectContext::canonicalizeDir(QFileInfo(d->filePath).absolutePath());
            if (d->ownerProjectId != 0 && d->ownerProjectId == m_project->id() && !m_project->isScratch()) {
                if (!askProjectTrustInteractive())
                    return;
            } else {
                if (!DocumentDialogs::askProjectTrust(this, trustDir))
                    return;
                ProjectContext::persistDirTrust(trustDir, true);
                d->explicitFileTrusted = true;
            }
        }
        // Riconfigura sempre il target se scratch, vuoto o percorso cambiato (#20 / N8)
        m_latex->configureProjectForDoc(d, false);
        m_latex->preview()->requestFull();
        return;
    }
    m_runCoord->runDocument(
        d, [this] { return askProjectTrustInteractive(); }, [this] { return saveTab(activeTabIndex(), false); });
}

void MainWindow::setTrusted(bool trusted, bool refreshProjectTools)
{
    if (trusted && !m_project->isScratch())
        m_project->grantTrust(true);
    const bool isTrusted = isProjectTrusted();
    const DocumentRecord *cur = activeTab();
    const bool latexAllowed =
        cur && cur->editor && cur->editor->isLatex() ? m_latex->isDocTrustedForCompile(cur) : isTrusted;
    m_latex->preview()->setEnabled(latexAllowed);
    const bool needTrustBanner =
        (!m_project->isScratch() && !isTrusted && !(cur && cur->isBuiltinSample)) ||
        (cur && cur->editor && cur->editor->isLatex() && !cur->filePath.isEmpty() && !latexAllowed);
    m_banners->setTrustBannerVisible(needTrustBanner);
    if (isTrusted && !m_project->isScratch()) {
        if (refreshProjectTools) {
            const QString dir = m_project->canonicalRoot();
            m_sidebar->gitPanel()->setProjectContext(m_project->id(), dir, true);
            LanguageRegistry::instance().reloadUserProfiles(dir + QStringLiteral("/.lesto/languages"));
            m_runCoord->refreshCMakeTargetsAsync();
        }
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

void MainWindow::refreshStatus() { m_pdf->refreshLatexStatus(); }
MainWindow::ViewMode MainWindow::viewMode() const { return m_pdf->viewMode(); }
void MainWindow::setViewMode(ViewMode mode) { m_pdf->setViewMode(mode); }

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
PdfDocumentTab *MainWindow::activePdfTab() const { return PdfCoordinator::pdfTabOf(activeTab()); }
MarkdownPreviewPane *MainWindow::markdownPreview() const { return m_markdown ? m_markdown->pane() : nullptr; }
FindReplaceBar *MainWindow::findReplaceBar() const { return m_focus ? m_focus->findReplaceBar() : nullptr; }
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
void MainWindow::setCloseConfirmHookForTest(std::function<int(DocumentId, const QString &)> hook) { m_dialogHooks.closeConfirmChoice = std::move(hook); }
void MainWindow::setSimulatedDelay(int ms) { m_latex->setSimulatedDelay(ms); }
void MainWindow::setExportPathForTest(const QString &path) { m_latex->setExportPathForTest(path); }
void MainWindow::exportPdf() { m_latex->exportPdf(); }
void MainWindow::syncTexForwardAt(int line1Based, int col0Based, bool isAutomatic) { m_latex->syncTexForwardAt(line1Based, col0Based, isAutomatic); }
void MainWindow::syncTexInverseAt(int page1Based, double xPt, double yPt) { m_latex->syncTexInverseAt(page1Based, xPt, yPt); }
void MainWindow::setRememberedLatexMain(const QString &chapterRelPath, const QString &mainRelPath) { m_latex->setRememberedMain(chapterRelPath, mainRelPath); }

void MainWindow::closeEvent(QCloseEvent *e)
{
    QVector<DocumentId> discardedIds;
    for (int i = 0; i < m_tabs->count(); ++i) {
        const DocumentId id = m_tabs->docIdAt(i);
        DocumentRecord *d = m_docs->record(id);
        if (!d || !d->editor || !d->editor->isModified())
            continue;
        m_tabs->setCurrentIndex(i);
        if (!DocumentDialogs::confirmCloseDocument(
                this, m_docs, id, m_tabs->tabText(i),
                [this](DocumentId docId) { return saveTab(m_tabs->visualIndexOfDoc(docId), false); }, true,
                m_dialogHooks)) {
            e->ignore();
            return;
        }
        if (d->editor && d->editor->isModified())
            discardedIds.push_back(id);
    }
    // Solo dopo conferma su TUTTE le schede: sincronizza il worker e rimuove le bozze scartate
    // PRIMA di deregistrare l'istanza.
    if (m_pdf) {
        if (m_pdf->isPdfDetached())
            m_pdf->setPdfDetached(false);
        if (m_pdf->isPdfAsTab())
            m_pdf->setPdfAsTab(false);
        if (m_pdf->isMarkdownAsTab())
            m_pdf->setMarkdownAsTab(false);
    }
    m_docs->finalizeDraftsForExit(discardedIds);
    persistSession();
    WordWrapCoordinator::flushPreferences();
    m_runCoord->stopExecution();
    m_runCoord->shutdownAllLsp();
    m_latex->preview()->setEnabled(false);
    SessionManager::unregisterInstance(m_instanceId);
    e->accept();
}
