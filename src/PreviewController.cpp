#include "PreviewController.h"

#include "Clock.h"
#include "LatexContext.h"
#include "ProjectMirror.h"
#include "TimingLog.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonObject>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

struct PreviewController::Active {
    enum Phase { Sync, Delay, Process, Post };
    Job job;
    CompileResult result;
    quint64 serial = 0;
    Phase phase = Sync;
    bool aborted = false;
    double phaseStart = 0;
    QString outDir;
    QPointer<QProcess> process;
    QTimer delayTimer;
    QTimer timeout;
};

PreviewController::PreviewController(QObject *parent) : QObject(parent)
{
    m_pool.setMaxThreadCount(1);
    m_debounce.setSingleShot(true);
    connect(&m_debounce, &QTimer::timeout, this, &PreviewController::onDebounce);
}

PreviewController::~PreviewController()
{
    if (m_active && m_active->process) {
        m_active->process->disconnect(this);
        m_active->process->kill();
        m_active->process->waitForFinished(1000);
    }
    m_pool.waitForDone();
}

void PreviewController::setProject(const QString &projectDir, const QString &mainRelPath)
{
    m_projectDir = QDir(projectDir).absolutePath();
    m_mainRel = mainRelPath;
    const QByteArray key = QCryptographicHash::hash(m_projectDir.toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
    m_cacheDir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/lesto/projects/" +
                 QString::fromLatin1(key);
    QDir().mkpath(m_cacheDir);
    m_mirror = std::make_shared<ProjectMirror>(m_projectDir, m_cacheDir + "/src");
}

void PreviewController::setEnabled(bool on)
{
    m_enabled = on;
    if (!on)
        m_debounce.stop();
    emit stateChanged();
}

void PreviewController::setMode(Mode m)
{
    m_mode = m;
    if (m == Mode::OnSave)
        m_debounce.stop();
    emit stateChanged();
}

void PreviewController::setBaseDebounceMs(int ms)
{
    m_baseDebounceMs = ms;
    if (!m_slow)
        m_debounceMs = ms;
}

PreviewController::State PreviewController::state() const
{
    if (m_active)
        return State::Compiling;
    if (m_debounce.isActive() || m_pendingDraft || m_pendingFull)
        return State::Waiting;
    return State::Idle;
}

std::optional<quint64> PreviewController::activeRev() const
{
    if (!m_active)
        return std::nullopt;
    return m_active->job.rev;
}

std::optional<quint64> PreviewController::pendingDraftRev() const
{
    if (!m_pendingDraft)
        return std::nullopt;
    return m_pendingDraft->rev;
}

void PreviewController::notifyEdit(quint64 rev)
{
    m_latestRev = rev;
    m_lastEditAt = Clock::nowMs();
    if (m_mode == Mode::Live && m_enabled)
        m_debounce.start(m_debounceMs);
    emit stateChanged();
}

void PreviewController::notifySaved()
{
    if (m_mode == Mode::OnSave)
        requestDraftNow();
}

void PreviewController::requestDraftNow()
{
    m_debounce.stop();
    onDebounce();
}

void PreviewController::onDebounce()
{
    if (!m_source || !m_enabled || m_projectDir.isEmpty())
        return;
    if (m_latestRev != 0 && m_latestRev == m_lastQueuedRev)
        return; // nessuna modifica dall'ultima richiesta
    Job job;
    job.kind = CompileResult::Draft;
    job.rev = m_latestRev;
    if (m_overlaysProvider) {
        job.overlays = m_overlaysProvider();
        if (job.overlays.contains(m_mainRel)) {
            job.text = job.overlays.value(m_mainRel);
        } else {
            QFile mf(QDir(m_projectDir).filePath(m_mainRel));
            job.text = mf.open(QIODevice::ReadOnly) ? mf.readAll() : m_source();
        }
    } else {
        job.text = m_source();
        job.overlays.insert(m_mainRel, job.text);
    }
    job.editedAt = m_lastEditAt;
    job.requestedAt = Clock::nowMs();
    m_lastQueuedRev = job.rev;
    enqueue(std::move(job));
}

void PreviewController::requestFull()
{
    if (!m_source || !m_enabled || m_projectDir.isEmpty())
        return;
    Job job;
    job.kind = CompileResult::Full;
    job.rev = m_latestRev;
    if (m_overlaysProvider) {
        job.overlays = m_overlaysProvider();
        if (job.overlays.contains(m_mainRel)) {
            job.text = job.overlays.value(m_mainRel);
        } else {
            QFile mf(QDir(m_projectDir).filePath(m_mainRel));
            job.text = mf.open(QIODevice::ReadOnly) ? mf.readAll() : m_source();
        }
    } else {
        job.text = m_source();
        job.overlays.insert(m_mainRel, job.text);
    }
    job.editedAt = m_lastEditAt;
    job.requestedAt = Clock::nowMs();
    enqueue(std::move(job));
}

void PreviewController::enqueue(Job job)
{
    if (job.kind == CompileResult::Full) {
        m_pendingFull = std::move(job);
        // L'esportazione ha priorità: la bozza in corso è comunque superata.
        if (m_active && m_active->job.kind == CompileResult::Draft)
            abortActive();
    } else {
        if (m_pendingDraft)
            TimingLog::instance().record("superseded", {{"rev", qint64(m_pendingDraft->rev)}, {"by", qint64(job.rev)}});
        m_pendingDraft = std::move(job);
    }
    if (!m_active)
        startNext();
    emit stateChanged();
}

QString PreviewController::engine(const QByteArray &text) const
{
    if (!m_engineOverride.isEmpty())
        return m_engineOverride;
    return LatexContext::detectEngine(QString::fromUtf8(text));
}

void PreviewController::startNext()
{
    if (m_active)
        return;
    std::optional<Job> next;
    if (m_pendingFull) {
        next.swap(m_pendingFull);
    } else if (m_pendingDraft) {
        next.swap(m_pendingDraft);
    }
    if (!next)
        return;

    m_active = std::make_unique<Active>();
    Active &a = *m_active;
    a.job = std::move(*next);
    a.serial = ++m_jobSerial;
    a.phase = Active::Sync;
    a.result.kind = a.job.kind;
    a.result.rev = a.job.rev;
    a.result.editedAt = a.job.editedAt;
    a.result.requestedAt = a.job.requestedAt;
    a.result.startedAt = Clock::nowMs();
    a.result.engine = engine(a.job.text);
    a.outDir = m_cacheDir + (a.job.kind == CompileResult::Full ? "/out-full" : "/out-draft");
    a.phaseStart = a.result.startedAt;
    ++m_startedJobs;

    // 1) Copia privata, nel lavoratore.
    auto mirror = m_mirror;
    QHash<QString, QByteArray> overlays = a.job.overlays.isEmpty()
                                              ? QHash<QString, QByteArray>{{m_mainRel, a.job.text}}
                                              : a.job.overlays;
    const QString outDir = a.outDir;
    auto *watcher = new QFutureWatcher<ProjectMirror::Stats>(this);
    const quint64 serial = a.serial;
    connect(watcher, &QFutureWatcher<ProjectMirror::Stats>::finished, this, [this, watcher, serial] {
        watcher->deleteLater();
        if (!m_active || m_active->serial != serial)
            return;
        Active &a = *m_active;
        const ProjectMirror::Stats st = watcher->result();
        a.result.syncMs = Clock::nowMs() - a.phaseStart;
        if (a.aborted) {
            finishActive(a.result);
            return;
        }
        if (!st.error.isEmpty())
            a.result.summary.warnings.push_back({LatexMessage::Warning, {}, 0, st.error});
        if (m_simulatedDelayMs > 0) {
            a.phase = Active::Delay;
            a.phaseStart = Clock::nowMs();
            a.delayTimer.setSingleShot(true);
            connect(&a.delayTimer, &QTimer::timeout, this, [this] {
                m_active->result.simulatedMs = Clock::nowMs() - m_active->phaseStart;
                launchProcess();
            });
            a.delayTimer.start(m_simulatedDelayMs);
        } else {
            launchProcess();
        }
    });
    watcher->setFuture(QtConcurrent::run(&m_pool, [mirror, overlays, outDir] {
        ProjectMirror::Stats st = mirror->sync(overlays);
        QDir().mkpath(outDir);
        for (const QString &d : mirror->directories())
            QDir().mkpath(outDir + '/' + d);
        return st;
    }));
    emit stateChanged();
}

void PreviewController::launchProcess()
{
    Active &a = *m_active;
    a.phase = Active::Process;
    const QString engine = a.result.engine;
    const QString exe = QStandardPaths::findExecutable(a.job.kind == CompileResult::Full ? QStringLiteral("latexmk") : engine);
    if (exe.isEmpty()) {
        a.result.failure = QStringLiteral("Manca %1 nel sistema: impossibile compilare.")
                               .arg(a.job.kind == CompileResult::Full ? QStringLiteral("latexmk") : engine);
        finishActive(a.result);
        return;
    }
    QStringList args;
    // Nessuno shell escape e nessun file di configurazione del progetto.
    const QStringList common{"-interaction=nonstopmode", "-halt-on-error", "-file-line-error", "-synctex=1"};
    if (a.job.kind == CompileResult::Full) {
        const QString flag = engine == "xelatex" ? "-pdfxe" : engine == "lualatex" ? "-pdflua" : "-pdf";
        args << "-norc" << flag << QStringLiteral("-%1=%1 -no-shell-escape %O %S").arg(engine) << common
             << "-outdir=" + a.outDir << m_mainRel;
    } else {
        args << "-no-shell-escape" << common << "-output-directory=" + a.outDir << m_mainRel;
    }
    a.result.command = exe + ' ' + args.join(' ');

    auto *p = new QProcess(this);
    a.process = p;
    p->setWorkingDirectory(m_cacheDir + "/src");
    p->setProgram(exe);
    p->setArguments(args);
    p->setStandardInputFile(QProcess::nullDevice());
    p->setProcessChannelMode(QProcess::MergedChannels);
    // L'output arriva anche nel file .log: lo scartiamo per non riempire i buffer.
    p->setStandardOutputFile(QProcess::nullDevice());
    const quint64 serial = a.serial;
    connect(p, &QProcess::finished, this, [this, p, serial](int code, QProcess::ExitStatus st) {
        p->deleteLater();
        if (!m_active || m_active->serial != serial)
            return;
        onProcessFinished(code, st, false);
    });
    connect(p, &QProcess::errorOccurred, this, [this, p, serial](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        p->deleteLater();
        if (!m_active || m_active->serial != serial)
            return;
        m_active->result.failure = QStringLiteral("Impossibile avviare %1").arg(p->program());
        finishActive(m_active->result);
    });
    a.timeout.setSingleShot(true);
    connect(&a.timeout, &QTimer::timeout, this, [this, serial] {
        if (!m_active || m_active->serial != serial || !m_active->process)
            return;
        m_active->result.failure = QStringLiteral("Compilazione interrotta: oltre il tempo massimo");
        m_active->process->kill();
    });
    a.timeout.start(a.job.kind == CompileResult::Full ? 180000 : 30000);
    a.phaseStart = Clock::nowMs();
    p->start();
}

void PreviewController::onProcessFinished(int exitCode, QProcess::ExitStatus status, bool)
{
    Active &a = *m_active;
    a.timeout.stop();
    a.result.compileMs = Clock::nowMs() - a.phaseStart;
    if (a.aborted) {
        finishActive(a.result);
        return;
    }
    a.phase = Active::Post;
    a.phaseStart = Clock::nowMs();

    // 2) Post-elaborazione nel lavoratore: lettura del log e copia del PDF della revisione.
    CompileResult base = a.result;
    const bool exitedOk = status == QProcess::NormalExit && exitCode == 0;
    const QString outDir = a.outDir;
    const QString job = QFileInfo(m_mainRel).completeBaseName();
    const QString pdfDir = m_cacheDir + "/pdf";
    const quint64 serial = a.serial;
    const QString source = QString::fromUtf8(a.job.text);
    auto *watcher = new QFutureWatcher<CompileResult>(this);
    connect(watcher, &QFutureWatcher<CompileResult>::finished, this, [this, watcher, serial] {
        watcher->deleteLater();
        if (!m_active || m_active->serial != serial)
            return;
        CompileResult r = watcher->result();
        r.postMs = Clock::nowMs() - m_active->phaseStart;
        finishActive(r);
    });
    watcher->setFuture(QtConcurrent::run(&m_pool, [base, exitedOk, outDir, job, pdfDir, source]() mutable {
        CompileResult r = base;
        QFile logFile(outDir + '/' + job + ".log");
        if (logFile.open(QIODevice::ReadOnly))
            r.log = QString::fromUtf8(logFile.readAll());
        r.summary.errors = {};
        LogSummary parsed = LogParser::parse(r.log, source);
        parsed.warnings = base.summary.warnings + parsed.warnings;
        r.summary = parsed;
        const QString pdf = outDir + '/' + job + ".pdf";
        if (exitedOk && QFileInfo::exists(pdf) && QFileInfo(pdf).size() > 0) {
            QDir().mkpath(pdfDir);
            const QString tag = QStringLiteral("%1-%2").arg(r.kind == CompileResult::Full ? "full" : "draft").arg(r.rev);
            const QString dst = pdfDir + "/rev-" + tag + ".pdf";
            QFile::remove(dst);
            if (QFile::copy(pdf, dst)) {
                r.ok = true;
                r.pdfPath = dst;
                const QString sync = outDir + '/' + job + ".synctex.gz";
                if (QFileInfo::exists(sync)) {
                    QFile::remove(pdfDir + "/rev-" + tag + ".synctex.gz");
                    if (QFile::copy(sync, pdfDir + "/rev-" + tag + ".synctex.gz"))
                        r.synctexPath = pdfDir + "/rev-" + tag + ".synctex.gz";
                }
            }
            // La bibliografia prodotta da latexmk serve anche alle anteprime successive.
            if (r.kind == CompileResult::Full) {
                const QString bbl = outDir + '/' + job + ".bbl";
                const QString draftBbl = QFileInfo(outDir).absolutePath() + "/out-draft/" + job + ".bbl";
                if (QFileInfo::exists(bbl)) {
                    QFile::remove(draftBbl);
                    QFile::copy(bbl, draftBbl);
                }
            }
            // Conserva solo le copie più recenti.
            QFileInfoList old = QDir(pdfDir).entryInfoList({"rev-*.pdf", "rev-*.synctex.gz"}, QDir::Files, QDir::Time);
            for (int i = 12; i < old.size(); ++i)
                QFile::remove(old.at(i).absoluteFilePath());
        } else if (r.failure.isEmpty() && r.summary.errors.isEmpty()) {
            r.failure = QStringLiteral("La compilazione non ha prodotto un PDF (codice %1)").arg(exitedOk ? 0 : 1);
        }
        return r;
    }));
}

void PreviewController::abortActive()
{
    if (!m_active)
        return;
    Active &a = *m_active;
    if (a.phase == Active::Post)
        return; // quasi finita: la lasciamo concludere, il controllo di revisione farà il resto
    a.aborted = true;
    TimingLog::instance().record("aborted", {{"rev", qint64(a.job.rev)}, {"phase", int(a.phase)}});
    if (a.phase == Active::Delay) {
        a.delayTimer.stop();
        finishActive(a.result);
    } else if (a.phase == Active::Process && a.process) {
        a.process->kill(); // finished arriverà in modo asincrono
    }
    // in fase Sync si attende la fine della copia, poi finishActive
}

void PreviewController::finishActive(CompileResult r)
{
    std::unique_ptr<Active> done = std::move(m_active);
    r.finishedAt = Clock::nowMs();
    if (!done->aborted) {
        if (r.kind == CompileResult::Draft && r.failure.isEmpty())
            recordDuration(r.compileMs + r.simulatedMs);
        deliver(r);
    }
    done.reset();
    startNext();
    emit stateChanged();
}

bool PreviewController::deliver(const CompileResult &r)
{
    QJsonObject f{{"rev", qint64(r.rev)},
                  {"type", r.kind == CompileResult::Full ? "full" : "draft"},
                  {"ok", r.ok},
                  {"engine", r.engine},
                  {"debounce_ms", r.requestedAt - r.editedAt},
                  {"queue_ms", r.startedAt - r.requestedAt},
                  {"sync_ms", r.syncMs},
                  {"simulated_ms", r.simulatedMs},
                  {"compile_ms", r.compileMs},
                  {"post_ms", r.postMs},
                  {"ready_ms", r.finishedAt - r.editedAt}};
    if (r.rev < m_newestDelivered) {
        ++m_discarded;
        f.insert("newest", qint64(m_newestDelivered));
        TimingLog::instance().record("discarded", f);
        return false;
    }
    m_newestDelivered = r.rev;
    TimingLog::instance().record("compile", f);
    emit resultReady(r);
    return true;
}

void PreviewController::recordDuration(double ms)
{
    m_recentDurations.push_back(ms);
    while (m_recentDurations.size() > 5)
        m_recentDurations.pop_front();
    if (m_recentDurations.size() < 3)
        return;
    auto last3 = std::vector<double>(m_recentDurations.end() - 3, m_recentDurations.end());
    const bool allSlow = std::all_of(last3.begin(), last3.end(), [](double d) { return d > 1000; });
    const bool allFast = std::all_of(last3.begin(), last3.end(), [](double d) { return d < 700; });
    if (allSlow) {
        std::sort(last3.begin(), last3.end());
        m_debounceMs = std::min(1200, m_baseDebounceMs + int(last3[1] * 0.4));
        if (!m_slow) {
            m_slow = true;
            emit slowCompilesDetected(true);
        }
    } else if (allFast && m_slow) {
        m_slow = false;
        m_debounceMs = m_baseDebounceMs;
        emit slowCompilesDetected(false);
    }
}
