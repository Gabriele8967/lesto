#pragma once

#include "FileExplorer.h"
#include "GitPanel.h"
#include "OutlinePanel.h"
#include "SearchPanel.h"

#include <QStackedWidget>
#include <QToolButton>
#include <QWidget>

// Barra laterale unificata (File / Cerca / Git) con cambio vista e chiusura.
class WorkspaceSidebar : public QWidget {
    Q_OBJECT
public:
    enum class View { Files = 0, Search = 1, Git = 2, Outline = 3 };

    explicit WorkspaceSidebar(QWidget *parent = nullptr);

    void showView(View view);
    View currentView() const { return static_cast<View>(m_stack->currentIndex()); }

    FileExplorer *explorer() const { return m_explorer; }
    SearchPanel *searchPanel() const { return m_searchPanel; }
    GitPanel *gitPanel() const { return m_gitPanel; }
    OutlinePanel *outline() const { return m_outline; }

signals:
    void closeRequested();

private:
    QToolButton *m_filesBtn = nullptr;
    QToolButton *m_searchBtn = nullptr;
    QToolButton *m_gitBtn = nullptr;
    QStackedWidget *m_stack = nullptr;
    FileExplorer *m_explorer = nullptr;
    SearchPanel *m_searchPanel = nullptr;
    GitPanel *m_gitPanel = nullptr;
    QToolButton *m_outlineBtn = nullptr;
    OutlinePanel *m_outline = nullptr;
};
