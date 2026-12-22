#pragma once

#include "LogParser.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QThreadPool>
#include <QTimer>

#include <deque>
#include <functional>
#include <memory>
#include <optional>

class ProjectMirror;

// Esito di una compilazione, sempre legato alla revisione del testo che l'ha prodotta.
struct CompileResult {
    enum Kind { Draft, Full };
    Kind kind = Draft;
    quint64 requestId = 0; // N5: distingue F5 da Esporta PDF sullo stesso target
    quint64 targetGen = 0;
    QString projectDir;
    QString mainRelPath;
    quint64 rev = 0;
    bool ok = false;
    QString pdfPath;     // copia del PDF dedicata a questa revisione
    QString synctexPath; // dati SyncTeX della stessa revisione, se presenti
    QString log;
    LogSummary summary;
    QString engine;
    QString command;     // comando effettivo, per i dettagli
    QString failure;     // errore di avvio o interruzione, se c'è
    // Tempi (orologio monotono, ms)
    double editedAt = 0;    // ultimo tasto della revisione
    double requestedAt = 0; // fine della pausa o richiesta esplicita
    double startedAt = 0;   // inizio del lavoro (dopo l'attesa in coda)
    double syncMs = 0;
    double simulatedMs = 0;
    double compileMs = 0;
    double postMs = 0;
    double finishedAt = 0;
    bool usedPrecompiledFmt = false;
};

// Gestisce la compilazione dell'anteprima e quella completa:
// pausa dopo l'ultimo tasto, revisioni numerate, una compilazione attiva e al
// massimo una bozza in attesa (la più recente), priorità all'esportazione,
// lavoro su una copia privata, nessuna attesa sincrona nel thread grafico.
class PreviewController : public QObject {
    Q_OBJECT
public:
    // Manual: compila solo su richiesta esplicita (Ricompila / F5), mai mentre si scrive.
    enum class Mode { Live, OnSave, Manual };
    enum class State { Idle, Waiting, Compiling };

    explicit PreviewController(QObject *parent = nullptr);
    ~PreviewController() override;

    // Identificatore dell'istanza Lesto: isola la workDir tra più finestre sullo stesso progetto (#18).
    void setInstanceId(const QString &instanceId);
    QString instanceId() const { return m_instanceId; }

    // Cartella del progetto e documento principale (relativo alla cartella).
    void setProject(const QString &projectDir, const QString &mainRelPath);
    QString projectDir() const { return m_projectDir; }
    QString mainRelPath() const { return m_mainRel; }
    quint64 targetGen() const { return m_targetGen; }
    QString cacheDir() const { return m_cacheDir; }
    QString mirrorSrcDir() const { return m_cacheDir.isEmpty() ? QString() : m_cacheDir + QStringLiteral("/src"); }

    // Funzione che restituisce il testo corrente del documento principale (chiamata nel thread grafico).
    void setSourceProvider(std::function<QByteArray()> provider) { m_source = std::move(provider); }
    // Funzione che restituisce tutte le bozze aperte (relPath → UTF-8) per progetti multi-file (spec §6).
    void setOverlaysProvider(std::function<QHash<QString, QByteArray>()> provider) { m_overlaysProvider = std::move(provider); }

    // Da chiamare a ogni modifica del testo con la nuova revisione.
    void notifyEdit(quint64 rev);
    void notifySaved();
    // F5 / Esporta PDF: compilazione completa con latexmk, con priorità sulle bozze.
    void requestFull(quint64 requestId = 0);
    // Compilazione immediata della bozza (senza pausa).
    void requestDraftNow();

    void setMode(Mode m);
    Mode mode() const { return m_mode; }
    void setBaseDebounceMs(int ms);
    int debounceMs() const { return m_debounceMs; }
    void setSimulatedDelayMs(int ms) { m_simulatedDelayMs = ms; }
    int simulatedDelayMs() const { return m_simulatedDelayMs; }
    void setEngineOverride(const QString &engine) { m_engineOverride = engine; }
    void setPrecompiledPreambleEnabled(bool on) { m_precompiledPreambleEnabled = on; }
    bool isPrecompiledPreambleEnabled() const { return m_precompiledPreambleEnabled; }

    struct PreambleSplit {
        bool valid = false;
        QByteArray preamble;
        QByteArray body;
        QString hash;
        int preambleNewlines = 0;
    };
    static PreambleSplit splitPreamble(const QByteArray &text);

    State state() const;
    quint64 latestRev() const { return m_latestRev; }
    quint64 newestDeliveredRev() const { return m_newestDelivered; }
    std::optional<quint64> activeRev() const;
    std::optional<quint64> pendingDraftRev() const;
    int startedJobs() const { return m_startedJobs; }
    int discardedResults() const { return m_discarded; }

    // Consegna un esito. Le risposte superate (revisione più vecchia di quella già
    // consegnata) vengono scartate e registrate. Pubblico per i test.
    bool deliver(const CompileResult &r);

    // Disabilita la compilazione (progetto non attendibile).
    void setEnabled(bool on);
    bool isEnabled() const { return m_enabled; }

signals:
    void stateChanged();
    void resultReady(const CompileResult &result);
    void slowCompilesDetected(bool slow);

private:
    struct Job {
        CompileResult::Kind kind = CompileResult::Draft;
        quint64 requestId = 0;
        quint64 targetGen = 0;
        QString projectDir;
        QString mainRelPath;
        quint64 rev = 0;
        QByteArray text;
        QHash<QString, QByteArray> overlays;
        double editedAt = 0;
        double requestedAt = 0;
        bool forceNoPrecompiledFmt = false;
    };
    struct Active;

    void onDebounce();
    void enqueue(Job job);
    void startNext();
    void launchProcess();
    void onProcessFinished(int exitCode, QProcess::ExitStatus status, bool timedOut);
    void finishActive(CompileResult r);
    void abortActive();
    void recordDuration(double ms);
    QString engine(const QByteArray &text) const;
    QString rawFmtPath(const QString &hash) const;
    QString manifestPath(const QString &hash) const;
    void schedulePreambleFormatBuild(const QString &hash, const QByteArray &preamble);

    QString m_instanceId;
    quint64 m_targetGen = 0;
    QString m_projectDir, m_mainRel, m_cacheDir;
    std::function<QByteArray()> m_source;
    std::function<QHash<QString, QByteArray>()> m_overlaysProvider;
    std::shared_ptr<ProjectMirror> m_mirror;
    QThreadPool m_pool; // un solo lavoratore: sincronizzazione e post-elaborazione in ordine

    QTimer m_debounce;
    Mode m_mode = Mode::Live;
    int m_baseDebounceMs = 120;
    int m_debounceMs = 120;
    int m_simulatedDelayMs = 0;
    QString m_engineOverride;
    bool m_enabled = true;

    quint64 m_latestRev = 0;
    double m_lastEditAt = 0;
    quint64 m_lastQueuedRev = 0;
    quint64 m_newestDelivered = 0;

    std::unique_ptr<Active> m_active;
    std::optional<Job> m_pendingDraft;
    std::optional<Job> m_pendingFull;
    std::deque<double> m_recentDurations;
    bool m_slow = false;
    int m_startedJobs = 0;
    int m_discarded = 0;
    quint64 m_jobSerial = 0;
    bool m_precompiledPreambleEnabled = true;
    QSet<QString> m_failedPreambleHashes;
    QSet<QString> m_buildingPreambleHashes;
    QPointer<QProcess> m_fmtBuildProc;
};
