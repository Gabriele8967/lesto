#pragma once

#include "LanguageProfile.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class BottomPanel;
class TerminalWidget;

struct RunRequest {
    QString languageId;
    QString filePath;      // vuoto se foglio senza nome
    QString draftId;       // usato per file temporaneo se filePath è vuoto
    QByteArray bufferText; // contenuto corrente (per prove senza nome)
    QString projectDir;
    QString selectedTarget; // bersaglio scelto nel progetto (o vuoto per auto)
    QString customCommand;  // comando personalizzato opzionale
};

struct RunPlan {
    QVector<RunStepSpec> steps;
    QString displayCommand;
    QString workingDir;
    QString binaryToClean; // rimosso prima di compilare per non eseguire mai un vecchio binario
    bool readsFromDisk = false;
    QString error;
};

// Gestisce l'esecuzione F5 e l'interruzione Shift+F5 (spec §3, §4):
// - prove singole senza nome in cartella temporanea privata;
// - progetti C/CMake, Rust/Cargo, Go, Python (.venv), profili JSON;
// - se la compilazione fallisce non avvia mai il vecchio binario;
// - mostra sempre il comando effettivo; supporta input interattivo nel PTY.
class RunController : public QObject {
    Q_OBJECT
public:
    explicit RunController(BottomPanel *panel, QObject *parent = nullptr);

    // Individua i possibili bersagli F5 nel progetto per il linguaggio corrente.
    static QStringList detectProjectTargets(const QString &projectDir, const QString &langId);

    // Costruisce il piano di esecuzione (testabile anche senza avviare processi).
    static RunPlan buildPlan(const RunRequest &req);

    // Rileva interprete Python del progetto (.venv / venv / sistema).
    static QString detectPythonInterpreter(const QString &projectDir, const QString &langId = QStringLiteral("python"));

    void run(const RunRequest &req);
    void stop();
    bool isRunning() const { return m_running; }
    QString lastDisplayCommand() const { return m_lastCommand; }
    int lastExitCode() const { return m_lastExitCode; }

signals:
    void runStarted(const QString &commandSummary);
    void runFinished(int exitCode, bool stoppedByUser);
    void runError(const QString &message);

private:
    void startStep(int index);
    void onStepFinished(int exitCode, bool crashed);

    BottomPanel *m_panel = nullptr;
    TerminalWidget *m_term = nullptr;
    RunPlan m_plan;
    int m_stepIndex = -1;
    bool m_running = false;
    bool m_stoppedByUser = false;
    QString m_lastCommand;
    int m_lastExitCode = 0;
};
