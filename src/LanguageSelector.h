#pragma once

#include <QDialog>
#include <QStringList>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QToolButton;
class QVBoxLayout;

struct LanguageSelectorContext {
    QString currentLangId;
    bool isEmptySheet = false;
    bool isLatex = false;
    QStringList runTargets;        // es. target CMake, binari Cargo, file main Python, ecc.
    QString selectedRunTarget;
    QString latexEngine;           // "", "pdflatex", "xelatex", "lualatex"
    QString latexMainFile;
};

// Tendina unificata per tutti i linguaggi (Ctrl+L, spec §3):
// - conserva in cima gli ultimi 4 linguaggi;
// - permette di cercare gli altri digitando il nome;
// - mostra solo le azioni pertinenti alla scheda corrente;
// - "Nuova prova in…", modello minimo su foglio vuoto, target F5, avviso strumento assente + Configura.
class LanguageSelectorPopup : public QDialog {
    Q_OBJECT
public:
    explicit LanguageSelectorPopup(QWidget *parent = nullptr);

    void openAt(const QPoint &globalPos, const LanguageSelectorContext &ctx);
    void openToolConfigDialog(const QString &langId, QWidget *parent = nullptr);

signals:
    void languageSelected(const QString &langId);
    void popupClosed();
    void newScratchRequested(const QString &langId);
    void insertTemplateRequested(const QString &langId);
    void runTargetSelected(const QString &target);
    void customRunCommandRequested();
    void latexEngineSelected(const QString &engine);
    void latexMainFileChooseRequested();
    void toolConfigured(const QString &langId);
    void newJsonProfileRequested();

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;
    void hideEvent(QHideEvent *e) override;

private:
    void rebuildList();
    void rebuildContextActions();
    void acceptCurrentLanguage();
    QString currentHighlightedLangId() const;

    LanguageSelectorContext m_ctx;
    QLineEdit *m_filter = nullptr;
    QListWidget *m_list = nullptr;
    QWidget *m_warningBox = nullptr;
    QLabel *m_warningLabel = nullptr;
    QToolButton *m_configBtn = nullptr;
    QWidget *m_actionsBox = nullptr;
    QVBoxLayout *m_actionsLayout = nullptr;
};
