#include "PdfCoordinator.h"

#include "EditorTabStrip.h"
#include "LatexCoordinator.h"
#include "LatexEditor.h"
#include "MarkdownCoordinator.h"
#include "MarkdownPreviewPane.h"
#include "PdfDocumentTab.h"
#include "PdfPreviewPane.h"
#include "PdfView.h"
#include "PreviewController.h"
#include "ProjectContext.h"

#include <QAction>
#include <QEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

PdfCoordinator::PdfCoordinator(UiRefs ui, Callbacks cb, QObject *parent)
    : QObject(parent), m_ui(ui), m_cb(std::move(cb))
{
    const QSettings s;
    m_previewShare = qBound(0.05, s.value(QStringLiteral("preview/share"), 0.5).toDouble(), 0.95);
    if (!s.value(QStringLiteral("preview/shown"), true).toBool())
        m_viewMode = ViewMode::SourceOnly;
    if (m_ui.workSplit)
        connect(m_ui.workSplit, &QSplitter::splitterMoved, this, [this](int, int index) { onSplitterMoved(index); });
}

PdfCoordinator::~PdfCoordinator()
{
    if (m_pdfAsTab && m_ui.tabStrip && m_ui.pdfPane) {
        const int idx = m_ui.tabStrip->indexOf(m_ui.pdfPane);
        if (idx >= 0)
            m_ui.tabStrip->removeTab(idx);
        if (m_ui.workSplit)
            m_ui.workSplit->addWidget(m_ui.pdfPane);
        m_pdfAsTab = false;
    }
    if (m_mdAsTab && m_ui.tabStrip && m_ui.markdown && m_ui.markdown->pane()) {
        MarkdownPreviewPane *mp = m_ui.markdown->pane();
        const int idx = m_ui.tabStrip->indexOf(mp);
        if (idx >= 0)
            m_ui.tabStrip->removeTab(idx);
        if (m_ui.workSplit)
            m_ui.workSplit->addWidget(mp);
        m_mdAsTab = false;
    }
    if (m_detachedWindow) {
        if (m_ui.pdfPane && m_ui.pdfPane->parentWidget() == m_detachedWindow) {
            m_ui.pdfPane->setParent(nullptr);
            if (m_ui.workSplit)
                m_ui.workSplit->addWidget(m_ui.pdfPane);
        }
        delete m_detachedWindow;
        m_detachedWindow = nullptr;
    }
}

QWidget *PdfCoordinator::currentPreviewWidget() const
{
    const DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
    if (d && d->editor && d->editor->isLatex())
        return m_ui.pdfPane;
    if (MarkdownCoordinator::isMarkdown(d) && m_ui.markdown)
        return m_ui.markdown->ensurePane();
    return nullptr;
}

bool PdfCoordinator::hasSidePreview() const
{
    const DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
    return (d && d->editor && d->editor->isLatex()) || MarkdownCoordinator::isMarkdown(d);
}

void PdfCoordinator::applyPreviewShare(QWidget *preview)
{
    const int pIdx = preview ? m_ui.workSplit->indexOf(preview) : -1;
    if (pIdx < 0)
        return;
    m_ui.workSplit->setCollapsible(pIdx, true);
    int total = m_ui.workSplit->width();
    if (total < 200)
        total = m_ui.hostWindow ? m_ui.hostWindow->width() : 1200;
    QList<int> sizes(m_ui.workSplit->count(), 0);
    if (m_ui.diffPane && m_ui.diffPane->isVisible() && m_ui.workSplit->indexOf(m_ui.diffPane) >= 0) {
        sizes[m_ui.workSplit->indexOf(m_ui.diffPane)] = 260;
        total = qMax(200, total - 260);
    }
    sizes[pIdx] = qRound(total * m_previewShare);
    sizes[0] = total - sizes[pIdx];
    m_ui.workSplit->setSizes(sizes);
}

void PdfCoordinator::onSplitterMoved(int handleIndex)
{
    const QWidget *preview = currentPreviewWidget();
    if (!preview || preview->isHidden() || m_ui.editorArea->isHidden())
        return;
    // Il rilascio del mouse decide se il pannello schiacciato contro il bordo va nascosto.
    if (QSplitterHandle *h = m_ui.workSplit->handle(handleIndex))
        h->installEventFilter(this);
    const QList<int> sizes = m_ui.workSplit->sizes();
    const int w = sizes.value(m_ui.workSplit->indexOf(const_cast<QWidget *>(preview)));
    if (w <= 0 || sizes.value(0) + w <= 0)
        return;
    m_previewShare = qBound(0.05, double(w) / (sizes.value(0) + w), 0.95);
}

bool PdfCoordinator::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_detachedWindow && e->type() == QEvent::Close) {
        setPdfDetached(false);
        e->ignore();
        return true;
    }
    if (e->type() == QEvent::MouseButtonRelease) {
        QTimer::singleShot(0, this, [this] {
            QWidget *preview = currentPreviewWidget();
            if (!preview || preview->isHidden())
                return;
            if (m_ui.workSplit->sizes().value(m_ui.workSplit->indexOf(preview)) == 0)
                setPreviewShownByUser(false);
            else
                QSettings().setValue(QStringLiteral("preview/share"), m_previewShare);
        });
    }
    return QObject::eventFilter(obj, e);
}

void PdfCoordinator::togglePreview()
{
    setPreviewShownByUser(m_viewMode != ViewMode::Split);
}

void PdfCoordinator::setPreviewShownByUser(bool shown)
{
    QSettings().setValue(QStringLiteral("preview/shown"), shown);
    setViewMode(shown ? ViewMode::Split : ViewMode::SourceOnly);
}

void PdfCoordinator::setPdfDetached(bool detached)
{
    if (m_pdfDetached == detached || !m_ui.pdfPane || !m_ui.workSplit)
        return;
    if (detached && m_pdfAsTab)
        setPdfAsTab(false);
    m_pdfDetached = detached;
    m_ui.pdfPane->setDetached(detached);

    if (detached) {
        if (!m_detachedWindow) {
            m_detachedWindow = new QWidget(nullptr, Qt::Window);
            m_detachedWindow->setWindowTitle(tr("Anteprima PDF — Lesto"));
            auto *lay = new QVBoxLayout(m_detachedWindow);
            lay->setContentsMargins(0, 0, 0, 0);
            lay->setSpacing(0);
            m_detachedWindow->resize(760, 920);
            if (m_ui.hostWindow)
                m_detachedWindow->move(m_ui.hostWindow->geometry().topRight() + QPoint(12, 0));
            m_detachedWindow->installEventFilter(this);
        }
        m_detachedWindow->layout()->addWidget(m_ui.pdfPane);
        m_ui.pdfPane->show();
        if (m_ui.editorArea)
            m_ui.editorArea->show();
        if (m_viewMode == ViewMode::SourceOnly)
            m_viewMode = ViewMode::Split;
        m_detachedWindow->show();
        m_detachedWindow->raise();
        m_detachedWindow->activateWindow();
    } else {
        m_ui.workSplit->addWidget(m_ui.pdfPane);
        if (m_detachedWindow)
            m_detachedWindow->hide();
        setViewMode(m_viewMode);
    }
    emit viewChanged();
}

void PdfCoordinator::removePreviewTab(QWidget *preview, QWidget *origin)
{
    // Dall'anteprima si torna al documento da cui era stata aperta, non alla scheda vicina.
    if (origin && m_ui.tabStrip->currentWidget() == preview && m_ui.tabStrip->indexOf(origin) >= 0)
        m_ui.tabStrip->setCurrentWidget(origin);
    if (const int idx = m_ui.tabStrip->indexOf(preview); idx >= 0)
        m_ui.tabStrip->removeTab(idx);
}

void PdfCoordinator::setPdfAsTab(bool asTab)
{
    if (m_pdfAsTab == asTab || !m_ui.pdfPane || !m_ui.workSplit || !m_ui.tabStrip)
        return;
    if (asTab && m_pdfDetached)
        setPdfDetached(false);
    m_pdfAsTab = asTab;
    m_ui.pdfPane->setTabMode(asTab);

    if (asTab) {
        if (m_viewMode == ViewMode::SourceOnly)
            m_viewMode = ViewMode::Split;
        m_pdfTabOrigin = m_ui.tabStrip->currentWidget();
        const int idx = m_ui.tabStrip->addTab(m_ui.pdfPane, tr("Anteprima PDF"));
        m_ui.tabStrip->setTabToolTip(idx, tr("Anteprima PDF LaTeX (doppio clic su una parola per tornare al sorgente)"));
        if (m_ui.editorArea)
            m_ui.editorArea->show();
        m_ui.tabStrip->setCurrentIndex(idx);
    } else {
        removePreviewTab(m_ui.pdfPane, m_pdfTabOrigin);
        m_ui.workSplit->addWidget(m_ui.pdfPane);
        setViewMode(m_viewMode);
    }
    emit viewChanged();
}

void PdfCoordinator::setMarkdownAsTab(bool asTab)
{
    if (m_mdAsTab == asTab || !m_ui.markdown || !m_ui.workSplit || !m_ui.tabStrip)
        return;
    MarkdownPreviewPane *mp = m_ui.markdown->ensurePane();
    if (!mp)
        return;
    m_mdAsTab = asTab;
    mp->setTabMode(asTab);

    if (asTab) {
        if (m_viewMode == ViewMode::SourceOnly)
            m_viewMode = ViewMode::Split;
        m_mdTabOrigin = m_ui.tabStrip->currentWidget();
        const int idx = m_ui.tabStrip->addTab(mp, tr("Anteprima Markdown"));
        m_ui.tabStrip->setTabToolTip(idx, tr("Anteprima Markdown a schermo intero"));
        if (m_ui.editorArea)
            m_ui.editorArea->show();
        m_ui.tabStrip->setCurrentIndex(idx);
    } else {
        removePreviewTab(mp, m_mdTabOrigin);
        m_ui.workSplit->addWidget(mp);
        setViewMode(m_viewMode);
    }
    emit viewChanged();
}

void PdfCoordinator::wirePdfPane()
{
    if (!m_ui.pdfPane)
        return;
    connect(m_ui.pdfPane, &PdfPreviewPane::detailsRequested, this, [this] {
        if (m_ui.latex)
            QMessageBox::information(m_ui.hostWindow, tr("Dettagli compilazione"), m_ui.latex->detailsTooltip());
    });
    connect(m_ui.pdfPane, &PdfPreviewPane::refreshSyncRequested, this, [this] {
        if (m_ui.latex)
            m_ui.latex->preview()->requestDraftNow();
    });
    connect(m_ui.pdfPane, &PdfPreviewPane::hideRequested, this, [this] {
        if (m_pdfAsTab)
            setPdfAsTab(false);
        setPreviewShownByUser(false);
    });
    connect(m_ui.pdfPane, &PdfPreviewPane::detachToggled, this, &PdfCoordinator::setPdfDetached);
    connect(m_ui.pdfPane, &PdfPreviewPane::tabModeToggled, this, &PdfCoordinator::setPdfAsTab);
    if (m_ui.markdown)
        connect(m_ui.markdown, &MarkdownCoordinator::tabModeToggled, this, &PdfCoordinator::setMarkdownAsTab);
    connect(m_ui.pdfPane, &PdfPreviewPane::invertPagesToggled, this,
            [this](bool on) { applyInvertPages(on, true); });

    const bool savedInvert = QSettings().value(QStringLiteral("pdf/invertPages"), false).toBool();
    applyInvertPages(savedInvert, false);
}

QAction *PdfCoordinator::attachInvertAction(QMenu *viewMenu)
{
    if (!viewMenu)
        return nullptr;
    m_invertAction = viewMenu->addAction(tr("Inverti pagina PDF"));
    m_invertAction->setCheckable(true);
    m_invertAction->setChecked(m_invertPages);
    connect(m_invertAction, &QAction::toggled, this, [this](bool on) { applyInvertPages(on, true); });
    return m_invertAction;
}

void PdfCoordinator::wirePdfTab(PdfDocumentTab *pdfTab)
{
    if (!pdfTab)
        return;
    pdfTab->setInvertPages(m_invertPages);
    connect(pdfTab, &PdfDocumentTab::viewStateChanged, this, [this] {
        if (m_cb.scheduleSessionPersist)
            m_cb.scheduleSessionPersist();
    });
}

PdfDocumentTab *PdfCoordinator::pdfTabOf(const DocumentRecord *doc)
{
    return doc ? qobject_cast<PdfDocumentTab *>(doc->customWidget.data()) : nullptr;
}

PdfDocumentTab *PdfCoordinator::activePdfTab() const
{
    return pdfTabOf(m_cb.activeDoc ? m_cb.activeDoc() : nullptr);
}

void PdfCoordinator::applyInvertPages(bool on, bool persist)
{
    m_invertPages = on;
    if (m_ui.pdfPane) {
        m_ui.pdfPane->setInvertPagesChecked(on);
        m_ui.pdfPane->pdfView()->setInvertPages(on);
    }
    if (PdfDocumentTab *pt = activePdfTab())
        pt->setInvertPages(on);
    if (m_invertAction && m_invertAction->isChecked() != on) {
        QSignalBlocker b(m_invertAction);
        m_invertAction->setChecked(on);
    }
    if (persist)
        QSettings().setValue(QStringLiteral("pdf/invertPages"), on);
}

void PdfCoordinator::restoreLatexPaneView(bool fitWidth, double zoom)
{
    if (!m_ui.pdfPane)
        return;
    if (fitWidth)
        m_ui.pdfPane->pdfView()->setFitWidth();
    else if (zoom > 0.2)
        m_ui.pdfPane->pdfView()->setZoomFactor(zoom);
}

void PdfCoordinator::restorePdfTabInitialView(PdfDocumentTab *pdfTab, int page, double zoom, bool fitWidth)
{
    if (pdfTab && (page > 0 || !fitWidth))
        pdfTab->setInitialView(page, zoom, fitWidth);
}

void PdfCoordinator::setViewMode(ViewMode mode)
{
    m_viewMode = mode;
    DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
    const bool isLatex = d && d->editor && d->editor->isLatex();
    const bool isMd = MarkdownCoordinator::isMarkdown(d);
    const bool hasSidePreview = isLatex || isMd;
    QWidget *previewWidget =
        isLatex ? static_cast<QWidget *>(m_ui.pdfPane)
                : (isMd && m_ui.markdown ? static_cast<QWidget *>(m_ui.markdown->ensurePane()) : nullptr);

    if (isLatex && m_ui.markdown && !m_mdAsTab)
        m_ui.markdown->clearAndHide();
    if (isMd && m_ui.pdfPane && !m_pdfAsTab) {
        if (m_pdfDetached && m_detachedWindow)
            m_detachedWindow->hide();
        else
            m_ui.pdfPane->hide();
    }

    if (isLatex && m_pdfAsTab) {
        m_ui.editorArea->show();
        if (mode == ViewMode::SourceOnly)
            setPdfAsTab(false);
        emit viewChanged();
        return;
    }
    if (isMd && m_mdAsTab) {
        m_ui.editorArea->show();
        if (mode == ViewMode::SourceOnly)
            setMarkdownAsTab(false);
        emit viewChanged();
        return;
    }

    if (isLatex && m_pdfDetached && m_detachedWindow) {
        m_ui.editorArea->show();
        if (mode == ViewMode::SourceOnly) {
            m_detachedWindow->hide();
        } else {
            m_ui.pdfPane->show();
            m_detachedWindow->show();
        }
        emit viewChanged();
        return;
    }

    if (mode == ViewMode::Split) {
        m_ui.editorArea->show();
        if (previewWidget) {
            previewWidget->show();
            applyPreviewShare(previewWidget);
        }
    } else if (mode == ViewMode::SourceOnly || !hasSidePreview) {
        m_viewMode = ViewMode::SourceOnly;
        m_ui.editorArea->show();
        if (previewWidget)
            previewWidget->hide();
    } else {
        m_ui.editorArea->hide();
        if (previewWidget)
            previewWidget->show();
    }
    enforceSmallScreenRule();
    emit viewChanged();
}

void PdfCoordinator::toggleSingleView()
{
    setViewMode(m_viewMode == ViewMode::SourceOnly ? ViewMode::PdfOnly : ViewMode::SourceOnly);
}

void PdfCoordinator::updateVisibilityForCurrentTab()
{
    DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
    const bool isLatex = d && d->editor && d->editor->isLatex();
    const bool isMd = MarkdownCoordinator::isMarkdown(d);
    if (m_ui.markdown)
        m_ui.markdown->detachEditorScroll();

    if (m_ui.previewModeButton)
        m_ui.previewModeButton->setVisible(isLatex);
    if (m_ui.logButton)
        m_ui.logButton->setVisible(isLatex);
    if (!isLatex) {
        if (m_pdfDetached && m_detachedWindow)
            m_detachedWindow->hide();
        else if (!m_pdfAsTab && m_ui.pdfPane)
            m_ui.pdfPane->hide();
        if (m_ui.logView)
            m_ui.logView->hide();
        if (m_ui.errorLabel)
            m_ui.errorLabel->clear();
        if (m_ui.hintLabel)
            m_ui.hintLabel->hide();
    }
    if (!isMd && !m_mdAsTab && m_ui.markdown)
        m_ui.markdown->clearAndHide();

    if (isLatex) {
        if (m_pdfAsTab) {
            m_ui.editorArea->show();
        } else if (m_pdfDetached && m_detachedWindow) {
            m_ui.editorArea->show();
            if (m_viewMode != ViewMode::SourceOnly) {
                m_ui.pdfPane->show();
                m_detachedWindow->show();
            } else {
                m_detachedWindow->hide();
            }
        } else {
            m_ui.editorArea->setVisible(m_viewMode != ViewMode::PdfOnly);
            if (m_ui.pdfPane) {
                const bool wasHidden = m_ui.pdfPane->isHidden();
                m_ui.pdfPane->setVisible(m_viewMode != ViewMode::SourceOnly);
                if (wasHidden && m_viewMode == ViewMode::Split)
                    applyPreviewShare(m_ui.pdfPane);
            }
            enforceSmallScreenRule();
        }
    } else if (isMd && m_ui.markdown) {
        MarkdownPreviewPane *pane = m_ui.markdown->ensurePane();
        if (m_mdAsTab) {
            m_ui.editorArea->show();
            m_ui.markdown->syncForDoc(d, true);
        } else {
            m_ui.editorArea->setVisible(m_viewMode != ViewMode::PdfOnly);
            const bool wasHidden = pane->isHidden();
            pane->setVisible(m_viewMode != ViewMode::SourceOnly);
            if (wasHidden && m_viewMode == ViewMode::Split)
                applyPreviewShare(pane);
            m_ui.markdown->attachEditorScroll(d->editor.data());
            m_ui.markdown->syncForDoc(d, true);
            enforceSmallScreenRule();
        }
    } else {
        m_ui.editorArea->show();
        if (m_autoClosedSidebarForPreview && m_ui.project && !m_ui.project->isScratch()) {
            m_autoClosedSidebarForPreview = false;
            if (m_cb.setSidebarVisible)
                m_cb.setSidebarVisible(true);
        }
    }
    emit viewChanged();
}

void PdfCoordinator::enforceSmallScreenRule()
{
    const bool previewVis =
        (!m_pdfDetached && !m_pdfAsTab && m_ui.pdfPane && m_ui.pdfPane->isVisible()) ||
        (!m_mdAsTab && m_ui.markdown && m_ui.markdown->isPaneVisible());
    if (!previewVis || !m_ui.editorArea || !m_ui.editorArea->isVisible())
        return;
    if (!m_cb.sidebarVisible || !m_cb.sidebarVisible())
        return;
    const int hostW = m_ui.hostWindow ? m_ui.hostWindow->width() : 0;
    const int sideW = m_ui.sidebar ? m_ui.sidebar->width() : 0;
    if ((hostW - sideW) / 2 < 440) {
        m_autoClosedSidebarForPreview = true;
        if (m_cb.setSidebarVisible)
            m_cb.setSidebarVisible(false);
    }
}

void PdfCoordinator::refreshLatexStatus()
{
    if (!m_ui.latex || !m_ui.pdfPane)
        return;
    const LatexStatusView st = m_ui.latex->statusSummary();
    m_ui.pdfPane->setStatusChip(st.chipText, st.chipColor);
    m_ui.pdfPane->setInfoText(st.pdfInfoText);
    m_ui.pdfPane->setSyncStaleVisible(st.syncTexStale);
}
