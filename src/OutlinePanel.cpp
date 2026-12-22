#include "OutlinePanel.h"

#include "LatexContext.h"
#include "LatexEditor.h"

#include <QHeaderView>
#include <QLabel>
#include <QSignalBlocker>
#include <QVBoxLayout>

OutlinePanel::OutlinePanel(QWidget *parent) : QWidget(parent)
{
    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    m_empty = new QLabel(tr("Qui compaiono le sezioni del documento LaTeX aperto."));
    m_empty->setWordWrap(true);
    m_empty->setMargin(10);
    m_empty->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    l->addWidget(m_empty, 1);
    m_tree = new QTreeWidget;
    m_tree->setHeaderHidden(true);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setIndentation(14);
    m_tree->hide();
    l->addWidget(m_tree, 1);
    m_timer.setSingleShot(true);
    m_timer.setInterval(300);
    connect(&m_timer, &QTimer::timeout, this, &OutlinePanel::rebuild);
    const auto go = [this](QTreeWidgetItem *it) {
        if (m_editor && it)
            m_editor->goToLine(it->data(0, Qt::UserRole).toInt() + 1);
    };
    connect(m_tree, &QTreeWidget::itemClicked, this, go);
    connect(m_tree, &QTreeWidget::itemActivated, this, go);
}

void OutlinePanel::setEditor(LatexEditor *editor)
{
    if (editor && !editor->isLatex())
        editor = nullptr;
    if (m_editor == editor)
        return;
    if (m_editor)
        disconnect(m_editor, nullptr, this, nullptr);
    m_editor = editor;
    m_shownRev = ~quint64(0);
    if (editor) {
        connect(editor, &LatexEditor::revisionChanged, this, [this] {
            if (isVisible())
                m_timer.start();
        });
        connect(editor, &QsciScintilla::cursorPositionChanged, this, [this] {
            if (isVisible())
                followCursor();
        });
    }
    if (isVisible())
        rebuild();
}

void OutlinePanel::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    rebuild();
}

void OutlinePanel::rebuild()
{
    if (m_editor && m_shownRev == m_editor->revision())
        return;
    m_shownRev = m_editor ? m_editor->revision() : ~quint64(0);
    m_tree->setUpdatesEnabled(false);
    m_tree->clear();
    m_items.clear();
    const auto list = m_editor ? LatexContext::headings(m_editor->text()) : QVector<LatexContext::Heading>();
    QVector<QPair<int, QTreeWidgetItem *>> parents;
    for (const LatexContext::Heading &h : list) {
        while (!parents.isEmpty() && parents.last().first >= h.level)
            parents.removeLast();
        auto *it = parents.isEmpty() ? new QTreeWidgetItem(m_tree) : new QTreeWidgetItem(parents.last().second);
        it->setText(0, h.title);
        it->setToolTip(0, h.title);
        it->setData(0, Qt::UserRole, h.line);
        parents << qMakePair(h.level, it);
        m_items << it;
    }
    m_tree->expandAll();
    m_tree->setUpdatesEnabled(true);
    m_tree->setVisible(!list.isEmpty());
    m_empty->setVisible(list.isEmpty());
    followCursor();
}

void OutlinePanel::followCursor()
{
    if (!m_editor)
        return;
    int line = 0, col = 0;
    m_editor->getCursorPosition(&line, &col);
    QTreeWidgetItem *current = nullptr;
    for (QTreeWidgetItem *it : std::as_const(m_items)) {
        if (it->data(0, Qt::UserRole).toInt() > line)
            break;
        current = it;
    }
    if (current == m_tree->currentItem())
        return;
    const QSignalBlocker block(m_tree);
    m_tree->setCurrentItem(current);
}
