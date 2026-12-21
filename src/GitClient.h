#pragma once

#include <QObject>
#include <QProcess>
#include <QQueue>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <functional>

struct GitFileEntry {
    QString relPath;
    QString origPath; // per rinominazioni
    QChar indexStatus = '.';
    QChar workTreeStatus = '.';
    bool untracked = false;
    bool unmerged = false;

    bool hasStaged() const { return !untracked && indexStatus != '.'; }
    bool hasUnstaged() const { return untracked || workTreeStatus != '.'; }
    Qt::CheckState checkState() const
    {
        if (hasStaged() && hasUnstaged())
            return Qt::PartiallyChecked;
        if (hasStaged())
            return Qt::Checked;
        return Qt::Unchecked;
    }
};

struct GitStatusSnapshot {
    quint64 repoGen = 0;
    bool isRepo = false;
    bool untrustedRepoDetected = false;
    bool gitAvailable = true;
    QString repoRoot;
    QString workTreeRoot;
    QString branch;
    QString upstream;
    int ahead = 0;
    int behind = 0;
    bool unbornHead = false;
    QVector<GitFileEntry> files;
    QString error;

    int modifiedCount() const { return files.size(); }
    QStringList stagedFiles() const
    {
        QStringList out;
        for (const auto &f : files)
            if (f.hasStaged())
                out << f.relPath;
        return out;
    }
};

struct GitPushTarget {
    bool ok = false;
    QString remote;
    QString localBranch;
    QString remoteBranch;
    QString remoteUrl;     // prima URL / riepilogo
    QStringList pushUrls;  // tutte le URL effettive di push (`remote get-url --push --all`, #15)
    bool setUpstream = false;
    QString error;

    QString displayDest() const
    {
        if (remote.isEmpty())
            return remoteBranch;
        return remote + QLatin1Char('/') + remoteBranch;
    }
};

struct GitCommandResult {
    bool ok = false;
    int exitCode = -1;
    QString stdoutText;
    QString stderrText;
};

// Backend Git CLI asincrono (spec §5):
// - usa git status --porcelain=v2 --branch -z senza contattare il remoto;
// - aggiornamenti raggruppati dopo salvataggi e operazioni Git;
// - una sola operazione di scrittura per repository alla volta;
// - nessun push forzato, reset distruttivo o scarto automatico.
class GitClient : public QObject {
    Q_OBJECT
public:
    enum class UpdateOutcome { UpToDate, FastForwarded, Diverged, NoUpstream, Error };
    Q_ENUM(UpdateOutcome)

    explicit GitClient(QObject *parent = nullptr);
    ~GitClient() override;

    void setContext(quint64 projectId, const QString &dirPath, bool trusted);
    void setRepositoryDir(const QString &dirPath);
    QString repositoryDir() const { return m_repoDir; }
    QString workTreeRoot() const { return m_workTreeRoot.isEmpty() ? m_repoDir : m_workTreeRoot; }
    bool isTrusted() const { return m_trusted; }
    quint64 projectId() const { return m_projectId; }
    quint64 repoGen() const { return m_repoGen; }
    const GitStatusSnapshot &lastStatus() const { return m_lastStatus; }
    bool isWriteBusy() const { return m_writeActive; }

    // Lettura locale asincrona (non tocca il remoto).
    void scheduleRefresh(int delayMs = 150);
    void refreshStatusNow();

    // Differenze riga per riga (distingue preparate nell'indice vs non preparate).
    void requestFileDiff(const QString &relPath, bool untracked = false);

    // Operazioni di scrittura serializzate (una per repository alla volta).
    void initRepository();
    void cloneRepository(const QString &url, const QString &destDir);
    void stageFile(const QString &relPath);
    void unstageFile(const QString &relPath);
    void commitStaged(const QString &message);
    void resolvePushTarget(std::function<void(const GitPushTarget &)> cb);
    void pushResolved(const GitPushTarget &target);
    void pushExplicit(const QString &remote = {}, const QString &branch = {});
    void updateFastForward();
    void listBranches();
    void createBranch(const QString &branchName);
    void checkoutBranch(const QString &branchName);

    // Parser testabili
    static GitStatusSnapshot parsePorcelainV2(const QByteArray &raw, const QString &repoRoot);
    static QStringList parseCheckoutConflictFiles(const QString &stderrText);

signals:
    void statusUpdated(const GitStatusSnapshot &status);
    void fileDiffReady(const QString &relPath, const QString &stagedDiff, const QString &unstagedDiff);
    void operationFinished(const QString &opName, bool ok, const QString &message);
    void pushFinished(bool ok, const QString &message);
    void updateFinished(UpdateOutcome outcome, const QString &message);
    void branchesReady(const QStringList &localBranches, const QString &currentBranch);
    void checkoutConflict(const QString &branchName, const QStringList &conflictingFiles, const QString &rawError);
    void repositoryCloned(const QString &destDir);

private:
    using DoneCallback = std::function<void(const GitCommandResult &)>;

    void runGitAsync(const QString &cwd,
                     const QStringList &args,
                     DoneCallback cb,
                     const QList<QPair<QString, QString>> &extraConfig = {});
    void runStatusWithWorkTree(quint64 gen, const QString &workTree);
    void enqueueWrite(std::function<void(std::function<void()>)> task);
    void drainWriteQueue();

    quint64 m_projectId = 0;
    quint64 m_repoGen = 0;
    bool m_trusted = true;
    QString m_repoDir;
    QString m_workTreeRoot;
    bool m_workTreeResolved = false;
    QString m_gitExe;
    GitStatusSnapshot m_lastStatus;
    QTimer m_refreshTimer;
    bool m_statusInFlight = false;
    bool m_statusQueued = false;

    bool m_writeActive = false;
    QQueue<std::function<void(std::function<void()>)>> m_writeQueue;
};
