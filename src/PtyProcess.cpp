#include "PtyProcess.h"

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

PtyProcess::PtyProcess(QObject *parent) : QObject(parent)
{
    m_reapTimer.setInterval(25);
    connect(&m_reapTimer, &QTimer::timeout, this, &PtyProcess::pollReap);

    m_killTimer.setSingleShot(true);
    m_killTimer.setInterval(250);
    connect(&m_killTimer, &QTimer::timeout, this, [this] {
        if (m_running && m_pid > 0) {
            ::kill(-pid_t(m_pid), SIGKILL);
            pollReap();
        }
    });
}

PtyProcess::~PtyProcess()
{
    if (m_running && m_pid > 0) {
        ::kill(-pid_t(m_pid), SIGKILL);
        int st = 0;
        ::waitpid(pid_t(m_pid), &st, 0);
        m_running = false;
    }
    cleanupFd();
}

void PtyProcess::cleanupFd()
{
    m_reapTimer.stop();
    m_killTimer.stop();
    if (m_readNotifier) {
        m_readNotifier->setEnabled(false);
        m_readNotifier->deleteLater();
        m_readNotifier = nullptr;
    }
    if (m_masterFd >= 0) {
        ::close(m_masterFd);
        m_masterFd = -1;
    }
}

bool PtyProcess::start(const QString &program, const QStringList &args, const QString &workingDir,
                       const QStringList &extraEnv, int cols, int rows)
{
    if (m_running)
        stopProcessTree();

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

    int master = -1, slave = -1;
    struct winsize ws {};
    ws.ws_col = static_cast<unsigned short>(qBound(20, cols, 500));
    ws.ws_row = static_cast<unsigned short>(qBound(5, rows, 200));

    if (::openpty(&master, &slave, nullptr, nullptr, &ws) < 0) {
        emit startFailed(tr("Impossibile aprire lo pseudoterminale: %1").arg(QString::fromLocal8Bit(std::strerror(errno))));
        return false;
    }

    // Chiudi i descrittori su exec
    ::fcntl(master, F_SETFD, FD_CLOEXEC);
    ::fcntl(slave, F_SETFD, FD_CLOEXEC);

    // Prepara argv e cwd prima di fork() (async-signal-safe nel figlio)
    const QByteArray progBytes = resolved.toLocal8Bit();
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
        emit startFailed(tr("Impossibile avviare il processo (fork fallita)."));
        return false;
    }

    if (pid == 0) {
        // Figlio: nuova sessione e proprio gruppo di processi
        ::setsid();
        ::ioctl(slave, TIOCSCTTY, 0);
        ::dup2(slave, STDIN_FILENO);
        ::dup2(slave, STDOUT_FILENO);
        ::dup2(slave, STDERR_FILENO);
        if (slave > STDERR_FILENO)
            ::close(slave);
        ::close(master);

        // Ripristina gestori segnali predefiniti
        ::signal(SIGINT, SIG_DFL);
        ::signal(SIGQUIT, SIG_DFL);
        ::signal(SIGTERM, SIG_DFL);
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
            // Prosegue nella directory ereditata se chdir fallisce
        }

        ::execv(progBytes.constData(), argv.data());
        _exit(127);
    }

    // Padre
    ::close(slave);
    const int flags = ::fcntl(master, F_GETFL, 0);
    if (flags >= 0)
        ::fcntl(master, F_SETFL, flags | O_NONBLOCK);

    m_masterFd = master;
    m_pid = pid;
    m_running = true;

    m_readNotifier = new QSocketNotifier(m_masterFd, QSocketNotifier::Read, this);
    connect(m_readNotifier, &QSocketNotifier::activated, this, &PtyProcess::onMasterReadable);
    m_reapTimer.start();
    return true;
}

void PtyProcess::onMasterReadable()
{
    if (m_masterFd < 0)
        return;

    // Legge al massimo 64 KiB per ciclo eventi: anche un flood continuo non blocca mai il thread grafico!
    QByteArray chunk;
    char buf[8192];
    int total = 0;
    while (total < 65536) {
        const ssize_t n = ::read(m_masterFd, buf, sizeof(buf));
        if (n > 0) {
            chunk.append(buf, int(n));
            total += int(n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            break;
        // EOF o EIO: il lato slave è stato chiuso
        if (!chunk.isEmpty())
            emit outputReady(chunk);
        if (m_readNotifier)
            m_readNotifier->setEnabled(false);
        pollReap();
        return;
    }
    if (!chunk.isEmpty())
        emit outputReady(chunk);
}

void PtyProcess::pollReap()
{
    if (!m_running || m_pid <= 0)
        return;
    int status = 0;
    const pid_t r = ::waitpid(pid_t(m_pid), &status, WNOHANG);
    if (r == 0)
        return; // ancora in esecuzione

    // Drena eventuali byte residui prima di chiudere il fd
    if (m_masterFd >= 0) {
        char buf[4096];
        QByteArray tail;
        for (int tries = 0; tries < 8; ++tries) {
            const ssize_t n = ::read(m_masterFd, buf, sizeof(buf));
            if (n > 0)
                tail.append(buf, int(n));
            else
                break;
        }
        if (!tail.isEmpty())
            emit outputReady(tail);
    }

    m_running = false;
    m_pid = -1;
    cleanupFd();

    int code = 0;
    bool crashed = false;
    if (r > 0) {
        if (WIFEXITED(status)) {
            code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            code = 128 + WTERMSIG(status);
            crashed = true;
        }
    }
    emit finished(code, crashed);
}

void PtyProcess::writeInput(const QByteArray &data)
{
    if (!m_running || m_masterFd < 0 || data.isEmpty())
        return;
    const char *p = data.constData();
    ssize_t left = data.size();
    while (left > 0) {
        const ssize_t w = ::write(m_masterFd, p, size_t(left));
        if (w > 0) {
            p += w;
            left -= w;
        } else if (errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

void PtyProcess::resize(int cols, int rows)
{
    if (m_masterFd < 0)
        return;
    struct winsize ws {};
    ws.ws_col = static_cast<unsigned short>(qBound(20, cols, 500));
    ws.ws_row = static_cast<unsigned short>(qBound(5, rows, 200));
    ::ioctl(m_masterFd, TIOCSWINSZ, &ws);
}

void PtyProcess::sendInterrupt()
{
    if (!m_running)
        return;
    writeInput(QByteArray("\x03", 1));
}

void PtyProcess::stopProcessTree()
{
    if (!m_running || m_pid <= 0)
        return;
    // Disabilita subito le letture dal PTY così un flood non occupa la coda di eventi
    if (m_readNotifier)
        m_readNotifier->setEnabled(false);
    ::kill(-pid_t(m_pid), SIGTERM);
    m_killTimer.start();
    pollReap();
}
