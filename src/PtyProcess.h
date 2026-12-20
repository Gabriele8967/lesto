#pragma once

#include <QByteArray>
#include <QObject>
#include <QSocketNotifier>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

// Adattatore di piattaforma per processi in pseudoterminale (Linux POSIX PTY).
// Ogni esecuzione vive in una sessione isolata con propri timer, descrittore master e
// gruppo di processi (setsid):
// - rilanciare start() mentre un processo è attivo isola il vecchio processo in ritiro
//   senza mai colpire il nuovo processo con il vecchio timer di SIGKILL;
// - stopProcessTree() garantisce l'escalation a SIGKILL sull'intero gruppo -pgid anche se
//   il capogruppo muore subito con SIGTERM ma un figlio ignora SIGTERM e SIGHUP;
// - la scrittura su PTY usa una coda asincrona (QSocketNotifier::Write) così gli incolla
//   lunghi non perdono mai byte su EAGAIN.
class PtyProcess : public QObject {
    Q_OBJECT
public:
    explicit PtyProcess(QObject *parent = nullptr);
    ~PtyProcess() override;

    bool start(const QString &program, const QStringList &args, const QString &workingDir,
               const QStringList &extraEnv = {}, int cols = 100, int rows = 30);

    bool isRunning() const;
    qint64 pid() const;

    void writeInput(const QByteArray &data);
    void resize(int cols, int rows);

    // Ferma l'intero gruppo di processi (SIGTERM -> SIGKILL garantito dopo 250 ms).
    void stopProcessTree();
    // Invia Ctrl+C (SIGINT) al gruppo in primo piano.
    void sendInterrupt();

signals:
    void outputReady(const QByteArray &data);
    void finished(int exitCode, bool crashed);
    void startFailed(const QString &error);

private:
    class Session;
    void retireActiveSession(bool emitFinishedSignal);

    Session *m_active = nullptr;
    Session *m_stoppingNotified = nullptr;
    QVector<Session *> m_retiring;
};
