#pragma once

#include <QByteArray>
#include <QObject>
#include <QSocketNotifier>
#include <QString>
#include <QStringList>
#include <QTimer>

// Adattatore di piattaforma per processi in pseudoterminale (Linux POSIX PTY).
// Ogni sessione gira nel proprio gruppo di processi (setsid), così stopProcessTree()
// ferma il processo e tutti i suoi figli senza toccare la shell personale (spec §4, §7).
class PtyProcess : public QObject {
    Q_OBJECT
public:
    explicit PtyProcess(QObject *parent = nullptr);
    ~PtyProcess() override;

    bool start(const QString &program, const QStringList &args, const QString &workingDir,
               const QStringList &extraEnv = {}, int cols = 100, int rows = 30);

    bool isRunning() const { return m_running; }
    qint64 pid() const { return m_pid; }

    void writeInput(const QByteArray &data);
    void resize(int cols, int rows);

    // Ferma l'intero gruppo di processi (SIGTERM -> SIGKILL dopo 250 ms).
    void stopProcessTree();
    // Invia Ctrl+C (SIGINT) al gruppo in primo piano.
    void sendInterrupt();

signals:
    void outputReady(const QByteArray &data);
    void finished(int exitCode, bool crashed);
    void startFailed(const QString &error);

private:
    void onMasterReadable();
    void pollReap();
    void cleanupFd();

    int m_masterFd = -1;
    qint64 m_pid = -1;
    bool m_running = false;
    QSocketNotifier *m_readNotifier = nullptr;
    QTimer m_reapTimer;
    QTimer m_killTimer;
};
