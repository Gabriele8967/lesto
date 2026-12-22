#pragma once

#include <QPointer>
#include <QTimer>
#include <QTreeWidget>
#include <QWidget>

class LatexEditor;
class QLabel;

// Struttura del documento LaTeX attivo: parti, capitoli, sezioni. Un clic porta al titolo.
class OutlinePanel : public QWidget {
    Q_OBJECT
public:
    explicit OutlinePanel(QWidget *parent = nullptr);
    void setEditor(LatexEditor *editor);
    QTreeWidget *tree() const { return m_tree; }

protected:
    void showEvent(QShowEvent *e) override;

private:
    void rebuild();
    void followCursor();
    QPointer<LatexEditor> m_editor;
    QTreeWidget *m_tree;
    QLabel *m_empty;
    QTimer m_timer;
    QVector<QTreeWidgetItem *> m_items; // nell'ordine del testo
    quint64 m_shownRev = ~quint64(0);
};
