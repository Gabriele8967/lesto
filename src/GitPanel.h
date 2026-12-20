#pragma once

#include "GitClient.h"

#include <QWidget>
#include <functional>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QToolButton;

// Pannello Git in una sola vista (spec §5):
// - Inizializza / Clona se manca il repository;
// - spunta a tre stati (non preparato / parziale / preparato) con conservazione selezioni esterne;
// - clic su un file → diff riga per riga (preparate vs da preparare);
// - Commit locale (riepilogo indice aggiornato + messaggio), Pubblica / Riprova pubblicazione, Aggiorna (ff-only);
// - clic sul branch → cerca, crea o cambia ramo con elenco file in conflitto.
class GitPanel : public QWidget {
    Q_OBJECT
public:
    explicit GitPanel(QWidget *parent = nullptr);

    void setProjectContext(quint64 projectId, const QString &dirPath, bool trusted);
    void setProjectDir(const QString &dirPath);
    void scheduleRefresh();
    void refreshNow();
    void applyTheme();

    GitClient *client() const { return m_git; }
    QString publishButtonText() const;
    QString feedbackText() const;
    QString stagedSummaryText() const;
    QListWidget *fileList() const { return m_files; }

    // Azioni dirette (usate anche nei test)
    void triggerCommit(const QString &message);
    void triggerPublish(bool skipConfirmDialog = false);
    void triggerUpdate();
    void setPublishConfirmHookForTest(std::function<bool(const QString &promptText, const GitPushTarget &target)> hook);

signals:
    void statusSummaryChanged(const QString &branch, int modifiedCount, bool isRepo);
    void showDiffRequested(const QString &relPath, const QString &stagedDiff, const QString &unstagedDiff);
    void openClonedFolderRequested(const QString &dirPath);
    void enableProjectTrustRequested();

private:
    void onStatusUpdated(const GitStatusSnapshot &st);
    void onItemChanged(QListWidgetItem *item);
    void onItemClicked(QListWidgetItem *item);
    void openBranchDialog();
    void openCloneDialog();
    void setFeedback(const QString &text, bool isError);
    void updatePublishButton();

    GitClient *m_git = nullptr;
    QStackedWidget *m_stack = nullptr;

    // Pagina 0: nessun repository
    QWidget *m_noRepoPage = nullptr;
    QPushButton *m_initBtn = nullptr;
    QPushButton *m_cloneBtn = nullptr;

    // Pagina 2: repository rilevato ma progetto non ancora attendibile (#4)
    QWidget *m_untrustedPage = nullptr;
    QPushButton *m_enableTrustBtn = nullptr;

    // Pagina 1: repository attivo
    QWidget *m_repoPage = nullptr;
    QToolButton *m_branchBtn = nullptr;
    QToolButton *m_refreshBtn = nullptr;
    QPushButton *m_updateBtn = nullptr;
    QPushButton *m_publishBtn = nullptr;
    QListWidget *m_files = nullptr;
    QLabel *m_stagedSummary = nullptr;
    QPlainTextEdit *m_commitMsg = nullptr;
    QPushButton *m_commitBtn = nullptr;
    QLabel *m_feedback = nullptr;

    bool m_updatingList = false;
    bool m_lastPushFailed = false;
    bool m_refreshDiffAfterStatus = false;
    QString m_selectedRelPath;
    QString m_pendingCommitMessage;
    quint64 m_pendingCommitRepoGen = 0;
    quint64 m_ctxProjectId = 0;
    QString m_ctxDir;
    bool m_ctxTrusted = false;
    bool m_ctxInitialized = false;
    std::function<bool(const QString &, const GitPushTarget &)> m_publishConfirmHook;
};
