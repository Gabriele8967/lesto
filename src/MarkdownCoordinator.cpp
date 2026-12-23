#include "MarkdownCoordinator.h"

#include "LatexEditor.h"
#include "MarkdownPreviewPane.h"

#include <QFileInfo>
#include <QSplitter>

#include <cmath>

MarkdownCoordinator::MarkdownCoordinator(QSplitter *workSplit,
                                         std::function<DocumentRecord *()> activeDocProvider,
                                         std::function<QString()> fallbackBaseDirProvider,
                                         QObject *parent)
    : QObject(parent),
      m_workSplit(workSplit),
      m_activeDoc(std::move(activeDocProvider)),
      m_fallbackBaseDir(std::move(fallbackBaseDirProvider))
{
}

bool MarkdownCoordinator::isMarkdown(const DocumentRecord *doc)
{
    return doc && doc->kind == DocumentKind::Text && doc->editor && doc->languageId == QLatin1String("markdown");
}

bool MarkdownCoordinator::activeTabIsMarkdown() const
{
    return isMarkdown(m_activeDoc ? m_activeDoc() : nullptr);
}

bool MarkdownCoordinator::isPaneVisible() const
{
    return m_pane && m_pane->isVisible();
}

MarkdownPreviewPane *MarkdownCoordinator::ensurePane()
{
    if (!m_pane) {
        m_pane = new MarkdownPreviewPane;
        m_pane->hide();
        connect(m_pane, &MarkdownPreviewPane::localFileLinkClicked, this, &MarkdownCoordinator::openLocalFileRequested);
        connect(m_pane, &MarkdownPreviewPane::blockedLinkClicked, this, &MarkdownCoordinator::blockedLinkClicked);
        connect(m_pane, &MarkdownPreviewPane::tabModeToggled, this, &MarkdownCoordinator::tabModeToggled);
        connect(m_pane, &MarkdownPreviewPane::scrolledToFraction, this, [this](double frac) {
            if (m_syncingFromPreview)
                return;
            DocumentRecord *d = m_activeDoc ? m_activeDoc() : nullptr;
            if (isMarkdown(d)) {
                m_syncingFromPreview = true;
                d->editor->scrollToDocLine(int(std::lround(frac * qMax(0, d->editor->lines() - 1))));
                m_syncingFromPreview = false;
            }
        });
        if (m_workSplit) {
            m_workSplit->addWidget(m_pane);
            m_workSplit->setStretchFactor(m_workSplit->indexOf(m_pane), 1);
        }
    }
    return m_pane;
}

void MarkdownCoordinator::syncForDoc(const DocumentRecord *doc, bool immediate)
{
    if (!isMarkdown(doc))
        return;
    MarkdownPreviewPane *p = ensurePane();
    const QString fallbackDir = m_fallbackBaseDir ? m_fallbackBaseDir() : QString();
    const QString baseDir = !doc->filePath.isEmpty() ? QFileInfo(doc->filePath).absolutePath() : fallbackDir;
    // Confine sandbox immagini locali: radice del progetto proprietario (se nel progetto),
    // altrimenti la sola cartella del file (o vuoto per fogli senza nome).
    const QString allowedRoot =
        !doc->ownerProjectDir.isEmpty() ? doc->ownerProjectDir : (!doc->filePath.isEmpty() ? baseDir : QString());
    QPointer<LatexEditor> ed = doc->editor;
    p->setDeferredSource([ed]() -> QString { return ed ? ed->text() : QString(); },
                         ed->lines(), baseDir, ed->revision(), immediate, allowedRoot);
}

void MarkdownCoordinator::attachEditorScroll(LatexEditor *ed)
{
    detachEditorScroll();
    if (!ed)
        return;
    m_scrollConn = connect(ed, &LatexEditor::viewportChanged, this, [this, ed] {
        if (m_syncingFromPreview || !m_pane || !m_pane->isVisible())
            return;
        const DocumentRecord *cur = m_activeDoc ? m_activeDoc() : nullptr;
        if (!cur || cur->editor.data() != ed)
            return;
        m_pane->syncFromEditorScroll(ed->firstVisibleDocLine(), ed->lines(), ed->isScrolledToBottom());
    });
}

void MarkdownCoordinator::detachEditorScroll()
{
    if (m_scrollConn)
        disconnect(m_scrollConn);
}

void MarkdownCoordinator::clearAndHide()
{
    detachEditorScroll();
    if (m_pane) {
        m_pane->clear();
        m_pane->hide();
    }
}

void MarkdownCoordinator::applyTheme()
{
    if (m_pane)
        m_pane->applyTheme();
}
