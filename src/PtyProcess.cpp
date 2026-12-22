#include "PtyProcess.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#ifdef __APPLE__
#include <util.h>
#else
#include <pty.h>
#endif
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <vector>

// Sessione isolata per una singola esecuzione PTY.
class PtyProcess::Session : public QObject {
public:
    explicit Session(QObject *parent = nullptr) : QObject(parent)
    {
        reapTimer.setInterval(20);
        connect(&reapTimer, &QTimer::timeout, this, &Session::pollReap);

        killTimer.setSingleShot(true);
        killTimer.setInterval(250);
        connect(&killTimer, &QTimer::timeout, this, &Session::escalateSigkill);
    }

    ~Session() override
    {
        forceKillSync();
        closeResources();
    }

    bool start(const QString &resolvedProg, const QStringList &args, const QString &workingDir,
               const QStringList &extraEnv, int cols, int rows, QString &errOut)
    {
        int master = -1, slave = -1;
        struct winsize ws {};
        ws.ws_col = static_cast<unsigned short>(qBound(20, cols, 500));
        ws.ws_row = static_cast<unsigned short>(qBound(5, rows, 200));

        if (::openpty(&master, &slave, nullptr, nullptr, &ws) < 0) {
            errOut = QObject::tr("Impossibile aprire lo pseudoterminale: %1")
                         .arg(QString::fromLocal8Bit(std::strerror(errno)));
            return false;
        }
        ::fcntl(master, F_SETFD, FD_CLOEXEC);
        ::fcntl(slave, F_SETFD, FD_CLOEXEC);

        // #21: pipe FD_CLOEXEC per sincronizzare setsid() del figlio prima che il padre torni,
        // eliminando la corsa pre-setsid in kill(-pgid, SIGKILL)!
        int syncPipe[2] = {-1, -1};
#ifdef __APPLE__
        const bool hasSyncPipe = (::pipe(syncPipe) == 0);
        if (hasSyncPipe) {
            ::fcntl(syncPipe[0], F_SETFD, FD_CLOEXEC);
            ::fcntl(syncPipe[1], F_SETFD, FD_CLOEXEC);
        }
#else
        const bool hasSyncPipe = (::pipe2(syncPipe, O_CLOEXEC) == 0);
#endif

        const QByteArray progBytes = resolvedProg.toLocal8Bit();
        const QByteArray cwdBytes = workingDir.isEmpty() ? QByteArray() : QDir(workingDir).absolutePath().toLocal8Bit();
        std::vector<QByteArray> argStorage;
        argStorage.reserve(size_t(args.size()) + 1);
        argStorage.push_back(progBytes);
        for (const QString &a : args)
            argStorage.push_back(a.toLocal8Bit());
        std::vector<char *> argv;
        argv.reserve(argStorage.size() + 1);
        for (QByteArray &b : argStorage)
            argv.push_back(b.data());
        argv.push_back(nullptr);

        std::vector<QByteArray> envStorage;
        for (const QString &e : extraEnv)
            envStorage.push_back(e.toLocal8Bit());

        const pid_t pid = ::fork();
        if (pid < 0) {
            ::close(master);
            ::close(slave);
            if (hasSyncPipe) {
                ::close(syncPipe[0]);
                ::close(syncPipe[1]);
            }
            errOut = QObject::tr("Impossibile avviare il processo (fork fallita).");
            return false;
        }

        if (pid == 0) {
            if (hasSyncPipe)
                ::close(syncPipe[0]);
            ::setsid();
            ::ioctl(slave, TIOCSCTTY, 0);
            if (hasSyncPipe) {
                const char ready = 1;
                const ssize_t wr = ::write(syncPipe[1], &ready, 1);
                Q_UNUSED(wr);
                ::close(syncPipe[1]);
            }
            ::dup2(slave, STDIN_FILENO);
            ::dup2(slave, STDOUT_FILENO);
            ::dup2(slave, STDERR_FILENO);
            if (slave > STDERR_FILENO)
                ::close(slave);
            ::close(master);

            ::signal(SIGINT, SIG_DFL);
            ::signal(SIGQUIT, SIG_DFL);
            ::signal(SIGTERM, SIG_DFL);
            ::signal(SIGHUP, SIG_DFL);
            ::signal(SIGPIPE, SIG_DFL);

            ::setenv("TERM", "xterm-256color", 1);
            ::setenv("COLORTERM", "truecolor", 1);
            for (const QByteArray &kv : envStorage) {
                const int eq = kv.indexOf('=');
                if (eq > 0) {
                    QByteArray k = kv.left(eq);
                    QByteArray v = kv.mid(eq + 1);
                    ::setenv(k.constData(), v.constData(), 1);
                }
            }
            if (!cwdBytes.isEmpty() && ::chdir(cwdBytes.constData()) != 0) {
                // Mantiene cwd ereditata
            }
            ::execv(progBytes.constData(), argv.data());
            _exit(127);
        }

        ::close(slave);
        // #21: handshake asincrono con QSocketNotifier + timeout (500 ms), MAI read() bloccante nel thread grafico!
        if (hasSyncPipe) {
            ::close(syncPipe[1]);
            const int sflags = ::fcntl(syncPipe[0], F_GETFL, 0);
            if (sflags >= 0)
                ::fcntl(syncPipe[0], F_SETFL, sflags | O_NONBLOCK);
            syncFd = syncPipe[0];
            pgrpReady = false;
            syncNotifier = new QSocketNotifier(syncFd, QSocketNotifier::Read, this);
            connect(syncNotifier, &QSocketNotifier::activated, this, &Session::onSyncReadable);
            syncTimeout.setSingleShot(true);
            syncTimeout.setInterval(500);
            connect(&syncTimeout, &QTimer::timeout, this, &Session::closeSyncPipe);
            syncTimeout.start();
        } else {
            pgrpReady = true;
        }
        const int flags = ::fcntl(master, F_GETFL, 0);
        if (flags >= 0)
            ::fcntl(master, F_SETFL, flags | O_NONBLOCK);

        masterFd = master;
        leaderPid = pid;
        pgid = pid;
        active = true;

        readNotifier = new QSocketNotifier(masterFd, QSocketNotifier::Read, this);
        connect(readNotifier, &QSocketNotifier::activated, this, &Session::onReadable);

        writeNotifier = new QSocketNotifier(masterFd, QSocketNotifier::Write, this);
        writeNotifier->setEnabled(false);
        connect(writeNotifier, &QSocketNotifier::activated, this, &Session::flushWrites);

        reapTimer.start();
        return true;
    }

    void onSyncReadable()
    {
        if (syncFd >= 0) {
            char buf[8];
            while (::read(syncFd, buf, sizeof(buf)) > 0) {
            }
        }
        pgrpReady = true;
        closeSyncPipe();
    }

    void closeSyncPipe()
    {
        syncTimeout.stop();
        if (syncNotifier) {
            syncNotifier->setEnabled(false);
            syncNotifier->deleteLater();
            syncNotifier = nullptr;
        }
        if (syncFd >= 0) {
            ::close(syncFd);
            syncFd = -1;
        }
    }

    void writeBytes(const QByteArray &data)
    {
        if (!active || stopping || masterFd < 0 || data.isEmpty())
            return;
        writeQueue.append(data);
        flushWrites();
    }

    void resize(int cols, int rows)
    {
        if (masterFd < 0)
            return;
        struct winsize ws {};
        ws.ws_col = static_cast<unsigned short>(qBound(20, cols, 500));
        ws.ws_row = static_cast<unsigned short>(qBound(5, rows, 200));
        ::ioctl(masterFd, TIOCSWINSZ, &ws);
    }

    // Avvia la terminazione ordinata dell'intero gruppo -pgid:
    // SIGTERM subito, poi SIGKILL garantito dopo 250 ms anche se il capogruppo muore prima.
    void beginStop()
    {
        if (stopping)
            return;
        stopping = true;
        active = false;
        if (readNotifier)
            readNotifier->setEnabled(false);
        if (writeNotifier)
            writeNotifier->setEnabled(false);
        writeQueue.clear();

        if (pgid > 0) {
            if (pgrpReady)
                ::kill(-pgid, SIGTERM);
            if (leaderPid > 0)
                ::kill(leaderPid, SIGTERM);
            killTimer.start();
        }
        if (!reapTimer.isActive())
            reapTimer.start();
        pollReap();
    }

    void forceKillSync()
    {
        // #21: chiude masterFd PRIMA di raccogliere il figlio, invia SIGKILL sia al gruppo sia al leader
        // e limita waitpid a <= 50 ms con thread reaper staccato in ripiego (mai blocco GUI!).
        closeResources();
        if (pgid > 0)
            ::kill(-pgid, SIGKILL);
        if (leaderPid > 0)
            ::kill(leaderPid, SIGKILL);
        if (leaderPid > 0 && !leaderReaped) {
            int st = 0;
            bool reaped = false;
            for (int attempt = 0; attempt < 10; ++attempt) {
                const pid_t r = ::waitpid(leaderPid, &st, WNOHANG);
                if (r > 0 || (r < 0 && errno == ECHILD)) {
                    reaped = true;
                    break;
                }
                ::usleep(5000);
            }
            if (!reaped) {
                const pid_t pidCopy = leaderPid;
                const pid_t pgidCopy = pgid;
                std::thread([pidCopy, pgidCopy] {
                    if (pgidCopy > 0)
                        ::kill(-pgidCopy, SIGKILL);
                    ::kill(pidCopy, SIGKILL);
                    int s = 0;
                    while (::waitpid(pidCopy, &s, 0) < 0 && errno == EINTR) {
                    }
                }).detach();
            }
            leaderReaped = true;
        }
        active = false;
        stopping = true;
    }

    void closeResources()
    {
        closeSyncPipe();
        reapTimer.stop();
        killTimer.stop();
        if (readNotifier) {
            readNotifier->setEnabled(false);
            readNotifier->deleteLater();
            readNotifier = nullptr;
        }
        if (writeNotifier) {
            writeNotifier->setEnabled(false);
            writeNotifier->deleteLater();
            writeNotifier = nullptr;
        }
        if (masterFd >= 0) {
            ::close(masterFd);
            masterFd = -1;
        }
    }

    bool groupStillAlive() const
    {
        if (pgid <= 0)
            return false;
        return ::kill(-pgid, 0) == 0 || errno == EPERM;
    }

    void onReadable()
    {
        if (masterFd < 0 || stopping)
            return;
        QByteArray chunk;
        char buf[8192];
        int total = 0;
        while (total < 65536) {
            const ssize_t n = ::read(masterFd, buf, sizeof(buf));
            if (n > 0) {
                chunk.append(buf, int(n));
                total += int(n);
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                break;
            if (!chunk.isEmpty() && onOutput)
                onOutput(chunk);
            if (readNotifier)
                readNotifier->setEnabled(false);
            pollReap();
            return;
        }
        if (!chunk.isEmpty() && onOutput)
            onOutput(chunk);
    }

    void flushWrites()
    {
        if (masterFd < 0 || writeQueue.isEmpty()) {
            if (writeNotifier)
                writeNotifier->setEnabled(false);
            return;
        }
        while (!writeQueue.isEmpty()) {
            const ssize_t w = ::write(masterFd, writeQueue.constData(), size_t(writeQueue.size()));
            if (w > 0) {
                writeQueue.remove(0, int(w));
            } else if (w < 0 && errno == EINTR) {
                continue;
            } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                if (writeNotifier)
                    writeNotifier->setEnabled(true);
                return;
            } else {
                writeQueue.clear();
                break;
            }
        }
        if (writeNotifier)
            writeNotifier->setEnabled(!writeQueue.isEmpty());
    }

    void escalateSigkill()
    {
        if (pgid > 0 && groupStillAlive())
            ::kill(-pgid, SIGKILL);
        pollReap();
    }

    void pollReap()
    {
        // 1) Raccoglie il capogruppo se terminato
        if (leaderPid > 0 && !leaderReaped) {
            int status = 0;
            const pid_t r = ::waitpid(leaderPid, &status, WNOHANG);
            if (r > 0) {
                leaderReaped = true;
                if (WIFEXITED(status)) {
                    exitCode = WEXITSTATUS(status);
                    crashed = false;
                } else if (WIFSIGNALED(status)) {
                    exitCode = 128 + WTERMSIG(status);
                    crashed = true;
                }
                // Drena eventuali byte finali dal PTY se non siamo in stop forzato
                if (!stopping && masterFd >= 0) {
                    char buf[4096];
                    QByteArray tail;
                    for (int tries = 0; tries < 16; ++tries) {
                        const ssize_t n = ::read(masterFd, buf, sizeof(buf));
                        if (n > 0)
                            tail.append(buf, int(n));
                        else
                            break;
                    }
                    if (!tail.isEmpty() && onOutput)
                        onOutput(tail);
                }
                // Chiude il lato master subito (invia SIGHUP ai figli se non l'ignorano),
                // ma NON ferma killTimer se ci sono ancora figli nel gruppo -pgid!
                if (readNotifier)
                    readNotifier->setEnabled(false);
                if (writeNotifier)
                    writeNotifier->setEnabled(false);
                if (masterFd >= 0) {
                    ::close(masterFd);
                    masterFd = -1;
                }
                if (active) {
                    active = false;
                    if (!finishedNotified && onFinished) {
                        finishedNotified = true;
                        onFinished(exitCode, crashed);
                    }
                }
            }
        }

        // 2) Se il processo è in arresto, attende che TUTTO il gruppo -pgid sia sparito
        if (stopping) {
            if (leaderReaped && !groupStillAlive()) {
                closeResources();
                if (!finishedNotified && onFinished) {
                    finishedNotified = true;
                    onFinished(exitCode, crashed);
                }
                if (onFullyDead)
                    onFullyDead(this);
            }
        } else if (leaderReaped) {
            // Fine naturale del processo principale
            closeResources();
            if (onFullyDead)
                onFullyDead(this);
        }
    }

    int masterFd = -1;
    int syncFd = -1;
    pid_t leaderPid = -1;
    pid_t pgid = -1;
    bool pgrpReady = false;
    bool active = false;
    bool stopping = false;
    bool leaderReaped = false;
    bool finishedNotified = false;
    int exitCode = 0;
    bool crashed = false;

    QSocketNotifier *syncNotifier = nullptr;
    QTimer syncTimeout;
    QSocketNotifier *readNotifier = nullptr;
    QSocketNotifier *writeNotifier = nullptr;
    QByteArray writeQueue;
    QTimer reapTimer;
    QTimer killTimer;

    std::function<void(const QByteArray &)> onOutput;
    std::function<void(int, bool)> onFinished;
    std::function<void(Session *)> onFullyDead;
};

// ------------------------------------------------------------------ PtyProcess

PtyProcess::PtyProcess(QObject *parent) : QObject(parent) {}

PtyProcess::~PtyProcess()
{
    if (m_active) {
        m_active->onOutput = nullptr;
        m_active->onFinished = nullptr;
        m_active->onFullyDead = nullptr;
        delete m_active;
        m_active = nullptr;
    }
    const auto retiring = m_retiring;
    m_retiring.clear();
    for (Session *s : retiring) {
        s->onOutput = nullptr;
        s->onFinished = nullptr;
        s->onFullyDead = nullptr;
        delete s;
    }
}

bool PtyProcess::isRunning() const
{
    return m_active != nullptr && m_active->active;
}

qint64 PtyProcess::pid() const
{
    return m_active ? qint64(m_active->leaderPid) : -1;
}

void PtyProcess::retireActiveSession(bool emitFinishedSignal)
{
    if (!m_active)
        return;
    Session *old = m_active;
    m_active = nullptr;

    old->onOutput = nullptr;
    if (!emitFinishedSignal)
        old->onFinished = nullptr;
    m_retiring.push_back(old);
    old->onFullyDead = [this](Session *dead) {
        m_retiring.removeAll(dead);
        dead->deleteLater();
    };
    old->beginStop();
}

bool PtyProcess::start(const QString &program, const QStringList &args, const QString &workingDir,
                       const QStringList &extraEnv, int cols, int rows)
{
    // Isola e termina l'eventuale sessione precedente senza interferire con la nuova!
    m_stoppingNotified = nullptr;
    if (m_active)
        retireActiveSession(false);

    QString resolved = program;
    if (!program.contains('/')) {
        resolved = QStandardPaths::findExecutable(program);
        if (resolved.isEmpty()) {
            emit startFailed(tr("Eseguibile non trovato: %1").arg(program));
            return false;
        }
    } else if (!QFileInfo::exists(program)) {
        emit startFailed(tr("File non trovato: %1").arg(program));
        return false;
    }

    auto *sess = new Session(this);
    sess->onOutput = [this, sess](const QByteArray &data) {
        if (m_active == sess)
            emit outputReady(data);
    };
    sess->onFinished = [this, sess](int code, bool crashed) {
        if (m_active == sess) {
            m_active = nullptr;
            emit finished(code, crashed);
        }
    };
    sess->onFullyDead = [this](Session *dead) {
        if (m_active == dead)
            m_active = nullptr;
        m_retiring.removeAll(dead);
        dead->deleteLater();
    };

    QString err;
    if (!sess->start(resolved, args, workingDir, extraEnv, cols, rows, err)) {
        delete sess;
        emit startFailed(err);
        return false;
    }
    m_active = sess;
    return true;
}

void PtyProcess::writeInput(const QByteArray &data)
{
    if (m_active)
        m_active->writeBytes(data);
}

void PtyProcess::resize(int cols, int rows)
{
    if (m_active)
        m_active->resize(cols, rows);
}

void PtyProcess::sendInterrupt()
{
    if (m_active)
        m_active->writeBytes(QByteArray("\x03", 1));
}

void PtyProcess::stopProcessTree()
{
    if (!m_active)
        return;
    Session *old = m_active;
    m_active = nullptr;
    m_stoppingNotified = old;
    old->onOutput = nullptr;
    old->onFinished = [this, old](int code, bool crashed) {
        if (m_stoppingNotified == old) {
            m_stoppingNotified = nullptr;
            emit finished(code, crashed);
        }
    };
    m_retiring.push_back(old);
    old->onFullyDead = [this](Session *dead) {
        if (m_stoppingNotified == dead)
            m_stoppingNotified = nullptr;
        m_retiring.removeAll(dead);
        dead->deleteLater();
    };
    old->beginStop();
}
