#include "BottomPanel.h"
#include "Icons.h"

#include "TerminalWidget.h"
#include "ThemeManager.h"

#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

BottomPanel::BottomPanel(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_header = new QWidget;
    auto *hl = new QHBoxLayout(m_header);
    hl->setContentsMargins(8, 3, 6, 3);
    hl->setSpacing(6);

    m_termBtn = new QToolButton;
    m_termBtn->setText(tr("Terminale"));
    m_termBtn->setCheckable(true);
    m_termBtn->setChecked(true);
    hl->addWidget(m_termBtn);

    m_runBtn = new QToolButton;
    m_runBtn->setText(tr("Esecuzione"));
    m_runBtn->setCheckable(true);
    hl->addWidget(m_runBtn);

    m_cmdLabel = new QLabel;
    m_cmdLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_cmdLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_cmdLabel->setMinimumWidth(0);
    hl->addWidget(m_cmdLabel, 1);

    m_statusBadge = new QLabel;
    hl->addWidget(m_statusBadge);

    m_stopBtn = new QToolButton;
    m_stopBtn->setText(tr("Ferma (Shift+F5)"));
    m_stopBtn->setToolTip(tr("Ferma il processo avviato con F5 e tutti i suoi figli senza chiudere la shell"));
    m_stopBtn->hide();
    connect(m_stopBtn, &QToolButton::clicked, this, &BottomPanel::stopRunRequested);
    hl->addWidget(m_stopBtn);

    m_clearBtn = new QToolButton;
    m_clearBtn->setText(tr("Pulisci"));
    connect(m_clearBtn, &QToolButton::clicked, this, [this] {
        if (currentView() == View::Terminal)
            m_shellTerm->clearOutput();
        else
            m_runTerm->clearOutput();
    });
    hl->addWidget(m_clearBtn);

    m_closeBtn = new QToolButton;
    Icons::bind(m_closeBtn, Icons::Id::Close);
    m_closeBtn->setToolTip(tr("Nascondi pannello inferiore (Ctrl+J)"));
    connect(m_closeBtn, &QToolButton::clicked, this, &BottomPanel::closeRequested);
    hl->addWidget(m_closeBtn);

    layout->addWidget(m_header);

    m_stack = new QStackedWidget;
    m_shellTerm = new TerminalWidget;
    m_runTerm = new TerminalWidget;
    m_stack->addWidget(m_shellTerm);
    m_stack->addWidget(m_runTerm);
    layout->addWidget(m_stack, 1);

    connect(m_termBtn, &QToolButton::clicked, this, [this] { showView(View::Terminal); });
    connect(m_runBtn, &QToolButton::clicked, this, [this] { showView(View::Run); });
    connect(m_runTerm, &TerminalWidget::errorLocationClicked, this, &BottomPanel::errorLocationClicked);
    connect(m_shellTerm, &TerminalWidget::errorLocationClicked, this, &BottomPanel::errorLocationClicked);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &BottomPanel::applyTheme);

    applyTheme();
}

void BottomPanel::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_header->setStyleSheet(QStringLiteral("background: %1; border-top: 1px solid %2; border-bottom: 1px solid %2;")
                                .arg(p.panelBg.name(), p.border.name()));
    m_cmdLabel->setStyleSheet(QStringLiteral("color: %1; font-family: monospace; font-size: 11px;").arg(p.fgMuted.name()));
    m_shellTerm->applyTheme();
    m_runTerm->applyTheme();
}

void BottomPanel::setProjectDir(const QString &dirPath)
{
    m_projectDir = dirPath;
    m_shellTerm->setBaseWorkingDir(dirPath);
    m_runTerm->setBaseWorkingDir(dirPath);
}

void BottomPanel::ensureShellStarted(const QString &initialDir)
{
    if (m_shellInitialized && m_shellTerm->isRunning())
        return;
    const QString cwd = !initialDir.isEmpty() ? initialDir
                        : (!m_projectDir.isEmpty() ? m_projectDir : QDir::currentPath());
    QString shell = qEnvironmentVariable("SHELL");
    if (shell.isEmpty() || !QFileInfo::exists(shell))
#ifdef __APPLE__
        shell = QStringLiteral("/bin/zsh");
#else
        shell = QStringLiteral("/bin/bash");
#endif
    m_shellTerm->setBaseWorkingDir(cwd);
    if (m_shellTerm->startProcess(shell, {}, cwd))
        m_shellInitialized = true;
}

void BottomPanel::openTerminalInDir(const QString &dirPath)
{
    showView(View::Terminal);
    if (!m_shellInitialized || !m_shellTerm->isRunning()) {
        ensureShellStarted(dirPath);
    } else if (!dirPath.isEmpty()) {
        QString escaped = dirPath;
        escaped.replace('\'', QStringLiteral("'\\''"));
        m_shellTerm->sendText(QStringLiteral("cd '%1'\r").arg(escaped));
    }
    m_shellTerm->focusTerminal();
}

void BottomPanel::showView(View view)
{
    m_stack->setCurrentIndex(int(view));
    m_termBtn->setChecked(view == View::Terminal);
    m_runBtn->setChecked(view == View::Run);
    if (view == View::Terminal) {
        ensureShellStarted();
        m_shellTerm->focusTerminal();
    } else {
        m_runTerm->focusTerminal();
    }
}

BottomPanel::View BottomPanel::currentView() const
{
    return m_stack->currentIndex() == int(View::Run) ? View::Run : View::Terminal;
}

void BottomPanel::setRunState(bool running, const QString &commandSummary, const QString &statusBadge)
{
    m_stopBtn->setVisible(running);
    if (!commandSummary.isEmpty()) {
        m_cmdLabel->setText(commandSummary);
        m_cmdLabel->setToolTip(commandSummary);
    }
    m_statusBadge->setText(statusBadge);
}
