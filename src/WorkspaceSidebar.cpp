#include "WorkspaceSidebar.h"
#include "Icons.h"

#include <QHBoxLayout>
#include <QVBoxLayout>

WorkspaceSidebar::WorkspaceSidebar(QWidget *parent)
    : QWidget(parent)
{
    setMinimumWidth(190);
    auto *sbl = new QVBoxLayout(this);
    sbl->setContentsMargins(0, 0, 0, 0);
    sbl->setSpacing(0);

    auto *sbSwitch = new QWidget;
    auto *swl = new QHBoxLayout(sbSwitch);
    swl->setContentsMargins(4, 3, 4, 3);
    swl->setSpacing(2);

    m_filesBtn = new QToolButton;
    m_filesBtn->setText(tr("File"));
    m_filesBtn->setCheckable(true);
    m_filesBtn->setChecked(true);

    m_searchBtn = new QToolButton;
    m_searchBtn->setText(tr("Cerca"));
    m_searchBtn->setCheckable(true);

    m_gitBtn = new QToolButton;
    m_gitBtn->setText(tr("Git"));
    m_gitBtn->setCheckable(true);

    auto *sbCloseBtn = new QToolButton;
    Icons::bind(sbCloseBtn, Icons::Id::Close);
    sbCloseBtn->setToolTip(tr("Chiudi barra laterale (Ctrl+B)"));

    swl->addWidget(m_filesBtn);
    swl->addWidget(m_searchBtn);
    swl->addWidget(m_gitBtn);
    swl->addStretch();
    swl->addWidget(sbCloseBtn);
    sbl->addWidget(sbSwitch);

    m_stack = new QStackedWidget;
    m_explorer = new FileExplorer;
    m_searchPanel = new SearchPanel;
    m_gitPanel = new GitPanel;
    m_stack->addWidget(m_explorer);
    m_stack->addWidget(m_searchPanel);
    m_stack->addWidget(m_gitPanel);
    sbl->addWidget(m_stack, 1);

    connect(m_filesBtn, &QToolButton::clicked, this, [this] { showView(View::Files); });
    connect(m_searchBtn, &QToolButton::clicked, this, [this] { showView(View::Search); });
    connect(m_gitBtn, &QToolButton::clicked, this, [this] { showView(View::Git); });
    connect(sbCloseBtn, &QToolButton::clicked, this, &WorkspaceSidebar::closeRequested);
}

void WorkspaceSidebar::showView(View view)
{
    m_stack->setCurrentIndex(int(view));
    m_filesBtn->setChecked(view == View::Files);
    m_searchBtn->setChecked(view == View::Search);
    m_gitBtn->setChecked(view == View::Git);
    if (view == View::Search)
        m_searchPanel->focusSearchInput();
}
