#include "EditorTabStrip.h"

#include "LatexEditor.h"

#include <QFileInfo>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QTabBar>

EditorTabStrip::EditorTabStrip(DocumentController *docs, QWidget *parent)
    : QTabWidget(parent), m_docs(docs)
{
    setDocumentMode(true);
    setTabsClosable(true);
    setMovable(true);
    setUsesScrollButtons(true);
    setMinimumWidth(200);

    connect(tabBar(), &QTabBar::tabMoved, this, [this](int, int) { emit tabOrderChanged(); });
    connect(tabBar(), &QTabBar::tabBarDoubleClicked, this, [this](int idx) {
        if (idx >= 0)
            emit previewPromoteRequested(idx);
        else
            emit newTabRequested();
    });
}

void EditorTabStrip::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && tabBar()) {
        const QPoint p = e->position().toPoint();
        if (p.y() <= tabBar()->height() + 4 && tabBar()->tabAt(tabBar()->mapFrom(this, p)) < 0) {
            emit newTabRequested();
            e->accept();
            return;
        }
    }
    QTabWidget::mouseDoubleClickEvent(e);
}

DocumentId EditorTabStrip::docIdAt(int index) const
{
    return (m_docs && index >= 0 && index < count()) ? m_docs->idForWidget(widget(index)) : 0;
}

DocumentId EditorTabStrip::activeDocId() const
{
    return m_docs ? m_docs->idForWidget(currentWidget()) : 0;
}

int EditorTabStrip::visualIndexOfDoc(DocumentId id) const
{
    DocumentRecord *d = m_docs ? m_docs->record(id) : nullptr;
    QWidget *w = d ? d->tabWidget() : nullptr;
    return w ? indexOf(w) : -1;
}

QVector<DocumentId> EditorTabStrip::visualDocIds() const
{
    QVector<DocumentId> out;
    out.reserve(count());
    for (int i = 0; i < count(); ++i)
        if (const DocumentId id = docIdAt(i); id != 0)
            out.append(id);
    return out;
}

int EditorTabStrip::addDocumentTab(DocumentId id, bool activate)
{
    DocumentRecord *d = m_docs ? m_docs->record(id) : nullptr;
    QWidget *w = d ? d->tabWidget() : nullptr;
    if (!d || !w)
        return -1;
    const int idx = addTab(w, tr("Senza nome %1").arg(d->id));
    updateDocumentTitle(id);
    if (activate)
        setCurrentIndex(idx);
    return idx;
}

void EditorTabStrip::replaceDocumentWidget(DocumentId id, QWidget *oldWidget, QWidget *newWidget)
{
    if (!oldWidget || !newWidget)
        return;
    const int idx = indexOf(oldWidget);
    if (idx < 0)
        return;
    const bool wasCurrent = (currentIndex() == idx);
    const QString txt = tabText(idx);
    const QString tip = tabToolTip(idx);
    QSignalBlocker b(this);
    removeTab(idx);
    insertTab(idx, newWidget, txt);
    setTabToolTip(idx, tip);
    if (wasCurrent)
        setCurrentIndex(idx);
    updateDocumentTitle(id);
}

void EditorTabStrip::removeDocumentTab(DocumentId id)
{
    const int idx = visualIndexOfDoc(id);
    if (idx < 0)
        return;
    QSignalBlocker b(this);
    removeTab(idx);
}

void EditorTabStrip::updateDocumentTitle(DocumentId id)
{
    const int idx = visualIndexOfDoc(id);
    DocumentRecord *d = m_docs ? m_docs->record(id) : nullptr;
    if (idx < 0 || !d)
        return;
    QString title = d->filePath.isEmpty() ? tr("Senza nome %1").arg(d->id) : QFileInfo(d->filePath).fileName();
    if (!d->conflictRecoveryTitle.isEmpty())
        title = d->conflictRecoveryTitle;
    else if (d->loadState == LoadState::Loading)
        title += tr(" (caricamento…)");
    else if (d->loadState == LoadState::LoadFailed)
        title += tr(" [non leggibile]");
    if (d->kind == DocumentKind::Text && d->forceReadOnly)
        title += tr(" [sola lettura]");
    if (d->editor && d->editor->isModified())
        title = QStringLiteral("● ") + title;
    setTabText(idx, title);
    setTabToolTip(idx, d->filePath.isEmpty() ? title : d->filePath);
    if (auto *bar = tabBar())
        bar->setTabData(idx, d->isPreview);
}

DocumentId EditorTabStrip::findReusableDocForOpen(bool preview) const
{
    if (!m_docs)
        return 0;
    if (preview) {
        for (DocumentId id : m_docs->allDocumentIds()) {
            const DocumentRecord *r = m_docs->record(id);
            if (!r || !r->isPreview)
                continue;
            if (r->kind != DocumentKind::Text ||
                (r->editor && !r->editor->isModified() && r->loadState != LoadState::Loading)) {
                return r->id;
            }
        }
    }
    if (count() == 1) {
        if (DocumentRecord *only = m_docs->record(docIdAt(0)); only && only->kind == DocumentKind::Text &&
            only->filePath.isEmpty() && only->editor && only->editor->length() == 0 && !only->editor->isModified() &&
            !only->hasRecoveredDraft) {
            return only->id;
        }
    }
    return 0;
}

DocumentId EditorTabStrip::findReusableEmptyDocForRecovery() const
{
    if (!m_docs || count() != 1)
        return 0;
    DocumentRecord *only = m_docs->record(docIdAt(0));
    if (only && only->filePath.isEmpty() && only->editor && only->editor->length() == 0 && !only->hasRecoveredDraft)
        return only->id;
    return 0;
}
