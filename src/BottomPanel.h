#pragma once

#include <QWidget>

class QLabel;
class QStackedWidget;
class QToolButton;
class TerminalWidget;

// Pannello inferiore (Ctrl+J, spec §4):
// esattamente DUE viste: "Terminale" (shell persistente) ed "Esecuzione" (programma F5).
class BottomPanel : public QWidget {
    Q_OBJECT
public:
    enum class View { Terminal = 0, Run = 1 };

    explicit BottomPanel(QWidget *parent = nullptr);

    void setProjectDir(const QString &dirPath);
    void ensureShellStarted(const QString &initialDir = {});
    void openTerminalInDir(const QString &dirPath);

    void showView(View view);
    View currentView() const;

    void setRunState(bool running, const QString &commandSummary = {}, const QString &statusBadge = {});

    TerminalWidget *shellTerminal() const { return m_shellTerm; }
    TerminalWidget *runTerminal() const { return m_runTerm; }

    void applyTheme();

signals:
    void stopRunRequested();
    void closeRequested();
    void errorLocationClicked(const QString &filePath, int line1Based, int col0Based);

private:
    QString m_projectDir;
    bool m_shellInitialized = false;

    QWidget *m_header = nullptr;
    QToolButton *m_termBtn = nullptr;
    QToolButton *m_runBtn = nullptr;
    QLabel *m_cmdLabel = nullptr;
    QLabel *m_statusBadge = nullptr;
    QToolButton *m_stopBtn = nullptr;
    QToolButton *m_clearBtn = nullptr;
    QToolButton *m_closeBtn = nullptr;

    QStackedWidget *m_stack = nullptr;
    TerminalWidget *m_shellTerm = nullptr;
    TerminalWidget *m_runTerm = nullptr;
};
