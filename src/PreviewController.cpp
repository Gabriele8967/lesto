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
    bool usedPrecompiledFmt = false;
    QString preambleHash;
    QByteArray preambleBytes;
    QString fmtPathNoExt;
    int preambleNewlines = 0;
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
    m_debounce.setTimerType(Qt::PreciseTimer);
    connect(&m_debounce, &QTimer::timeout, this, &PreviewController::onDebounce);
}

PreviewController::~PreviewController()
{
    if (m_fmtBuildProc) {
        m_fmtBuildProc->disconnect(this);
        m_fmtBuildProc->kill();
        m_fmtBuildProc->waitForFinished(500);
    }
    if (m_active && m_active->process) {
        m_active->process->disconnect(this);
        m_active->process->kill();
        m_active->process->waitForFinished(1000);
    }
    m_pool.waitForDone();
}

PreviewController::PreambleSplit PreviewController::splitPreamble(const QByteArray &text)
{
    PreambleSplit out;
    int pos = 0;
    int beginDocPos = -1;
    while (pos < text.size()) {
        int lineEnd = text.indexOf('\n', pos);
        if (lineEnd < 0)
            lineEnd = text.size();
        // Trova eventuale commento % non preceduto da backslash
        int commentPos = lineEnd;
        for (int i = pos; i < lineEnd; ++i) {
            if (text.at(i) == '%' && (i == pos || text.at(i - 1) != '\\')) {
                commentPos = i;
                break;
            }
        }
        const QByteArray codePart = text.mid(pos, commentPos - pos);
        const int idx = codePart.indexOf("\\begin{document}");
        if (idx >= 0) {
            beginDocPos = pos + idx;
            break;
        }
        pos = (lineEnd < text.size()) ? lineEnd + 1 : text.size();
    }
    if (beginDocPos <= 0)
        return out;

    const QByteArray preamble = text.left(beginDocPos);
    if (!preamble.contains("\\documentclass"))
        return out;
    // Evita preamboli con \input/\include (potrebbero cambiare su disco) o \dump espliciti
    if (preamble.contains("\\input") || preamble.contains("\\include") || preamble.contains("\\dump"))
        return out;

    out.valid = true;
    out.preamble = preamble;
    out.preambleNewlines = int(preamble.count('\n'));
    out.body = QByteArray(out.preambleNewlines, '\n') + text.mid(beginDocPos);
    out.hash = QString::fromLatin1(
        QCryptographicHash::hash(preamble, QCryptographicHash::Sha256).toHex().left(16));
    return out;
}

QString PreviewController::rawFmtPath(const QString &hash) const
{
    return m_cacheDir + QStringLiteral("/fmt/pre-") + hash + QStringLiteral(".raw.fmt");
}

void PreviewController::schedulePreambleFormatBuild(const QString &hash, const QByteArray &preamble)
{
    if (!m_precompiledPreambleEnabled || m_cacheDir.isEmpty() || hash.isEmpty())
        return;
    if (m_failedPreambleHashes.contains(hash) || m_buildingPreambleHashes.contains(hash))
        return;
    if (QFileInfo::exists(rawFmtPath(hash)))
        return;
    if (m_fmtBuildProc && m_fmtBuildProc->state() != QProcess::NotRunning)
        return;

    const QString pdflatex = QStandardPaths::findExecutable(QStringLiteral("pdflatex"));
    if (pdflatex.isEmpty())
        return;

    const QString fmtDir = m_cacheDir + QStringLiteral("/fmt");
    QDir().mkpath(fmtDir);
    const QString preTex = fmtDir + QStringLiteral("/pre-") + hash + QStringLiteral(".tex");
    {
        QFile f(preTex);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return;
        f.write(preamble);
        f.write("\n\\dump\n");
    }

    m_buildingPreambleHashes.insert(hash);
    auto *p = new QProcess(this);
    m_fmtBuildProc = p;
    p->setWorkingDirectory(m_cacheDir + QStringLiteral("/src"));
    p->setProgram(pdflatex);
    p->setArguments({QStringLiteral("-ini"), QStringLiteral("-no-shell-escape"),
                     QStringLiteral("-interaction=nonstopmode"), QStringLiteral("-halt-on-error"),
                     QStringLiteral("-jobname=pre-") + hash, QStringLiteral("-output-directory=") + fmtDir,
                     QStringLiteral("&pdflatex"), preTex});
    p->setStandardInputFile(QProcess::nullDevice());
    p->setProcessChannelMode(QProcess::MergedChannels);
    p->setStandardOutputFile(QProcess::nullDevice());

    auto *killTimer = new QTimer(p);
    killTimer->setSingleShot(true);
    connect(killTimer, &QTimer::timeout, p, [p] {
        if (p->state() != QProcess::NotRunning)
            p->kill();
    });
    killTimer->start(15000);

    connect(p, &QProcess::finished, this, [this, p, hash, fmtDir, preTex](int code, QProcess::ExitStatus st) {
        p->deleteLater();
        if (m_fmtBuildProc == p)
            m_fmtBuildProc = nullptr;
        const QString gzFmt = fmtDir + QStringLiteral("/pre-") + hash + QStringLiteral(".fmt");
        const QString rawFmt = rawFmtPath(hash);
        if (st != QProcess::NormalExit || code != 0 || !QFileInfo::exists(gzFmt)) {
            m_buildingPreambleHashes.remove(hash);
            m_failedPreambleHashes.insert(hash);
            QFile::remove(preTex);
            QFile::remove(gzFmt);
            QFile::remove(fmtDir + QStringLiteral("/pre-") + hash + QStringLiteral(".log"));
            return;
        }
        // Decompressione asincrona del file .fmt (pdftex accetta .fmt non compressi: -125 ms a ogni avvio!)
        auto *watcher = new QFutureWatcher<bool>(this);
        connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, hash] {
            const bool ok = watcher->result();
            watcher->deleteLater();
            m_buildingPreambleHashes.remove(hash);
            if (!ok)
                m_failedPreambleHashes.insert(hash);
        });
        watcher->setFuture(QtConcurrent::run([fmtDir, hash, gzFmt, rawFmt, preTex]() -> bool {
            const QString tmpRaw = rawFmt + QStringLiteral(".tmp");
            QFile::remove(tmpRaw);
            bool unpacked = false;
            // Verifica magic gzip (0x1f 0x8b)
            bool isGzip = false;
            {
                QFile gf(gzFmt);
                if (gf.open(QIODevice::ReadOnly)) {
                    const QByteArray hdr = gf.read(2);
                    isGzip = (hdr.size() == 2 && static_cast<unsigned char>(hdr[0]) == 0x1f &&
                              static_cast<unsigned char>(hdr[1]) == 0x8b);
                }
            }
            if (isGzip) {
                const QString gzip = QStandardPaths::findExecutable(QStringLiteral("gzip"));
                if (!gzip.isEmpty()) {
                    QProcess gp;
                    gp.setStandardOutputFile(tmpRaw);
                    gp.start(gzip, {QStringLiteral("-dc"), gzFmt});
                    unpacked = gp.waitForFinished(10000) && gp.exitStatus() == QProcess::NormalExit &&
                               gp.exitCode() == 0 && QFileInfo(tmpRaw).size() > 0;
                }
            } else {
                unpacked = QFile::rename(gzFmt, tmpRaw) || QFile::copy(gzFmt, tmpRaw);
            }
            QFile::remove(gzFmt);
            QFile::remove(preTex);
            QFile::remove(fmtDir + QStringLiteral("/pre-") + hash + QStringLiteral(".log"));
            if (!unpacked) {
                QFile::remove(tmpRaw);
                return false;
            }
            QFile::remove(rawFmt);
            if (!QFile::rename(tmpRaw, rawFmt)) {
                QFile::remove(tmpRaw);
                return false;
            }
            // Conserva al massimo 4 formati precompilati recenti nella cache
            const QFileInfoList old = QDir(fmtDir).entryInfoList({QStringLiteral("pre-*.raw.fmt")}, QDir::Files, QDir::Time);
            for (int i = 4; i < old.size(); ++i)
                QFile::remove(old.at(i).absoluteFilePath());
            return true;
        }));
    });
    connect(p, &QProcess::errorOccurred, this, [this, p, hash](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        p->deleteLater();
        if (m_fmtBuildProc == p)
            m_fmtBuildProc = nullptr;
        m_buildingPreambleHashes.remove(hash);
        m_failedPreambleHashes.insert(hash);
    });
    p->start();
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

    // Ottimizzazione anteprima (spec §8): se abbiamo un formato precompilato non compresso del preambolo
    // per pdflatex in modalità Draft, lo usiamo sostituendo il preambolo con righe vuote (SyncTeX esatto!).
    if (a.job.kind == CompileResult::Draft && a.result.engine == QLatin1String("pdflatex") &&
        m_precompiledPreambleEnabled && !a.job.forceNoPrecompiledFmt) {
        const PreambleSplit sp = splitPreamble(a.job.text);
        if (sp.valid && !m_failedPreambleHashes.contains(sp.hash)) {
            a.preambleHash = sp.hash;
            a.preambleBytes = sp.preamble;
            a.preambleNewlines = sp.preambleNewlines;
            const QString rawFmt = rawFmtPath(sp.hash);
            if (QFileInfo::exists(rawFmt)) {
                a.usedPrecompiledFmt = true;
                a.result.usedPrecompiledFmt = true;
                a.fmtPathNoExt = m_cacheDir + QStringLiteral("/fmt/pre-") + sp.hash + QStringLiteral(".raw");
                overlays.insert(m_mainRel, sp.body);
            }
        }
    }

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
        args << "-no-shell-escape";
        if (a.usedPrecompiledFmt && !a.fmtPathNoExt.isEmpty())
            args << "-fmt" << a.fmtPathNoExt;
        args << common << "-output-directory=" + a.outDir << m_mainRel;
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
    const bool usedFmt = a.usedPrecompiledFmt;
    const int preambleNewlines = a.preambleNewlines;

    struct PostOut {
        CompileResult result;
        bool needsFallbackRetry = false;
    };

    auto *watcher = new QFutureWatcher<PostOut>(this);
    connect(watcher, &QFutureWatcher<PostOut>::finished, this, [this, watcher, serial] {
        watcher->deleteLater();
        if (!m_active || m_active->serial != serial)
            return;
        PostOut po = watcher->result();
        po.result.postMs = Clock::nowMs() - m_active->phaseStart;

        // Ripiego automatico trasparente se il formato precompilato fallisce!
        if (po.needsFallbackRetry && !m_active->aborted) {
            const QString badHash = m_active->preambleHash;
            m_failedPreambleHashes.insert(badHash);
            QFile::remove(rawFmtPath(badHash));
            Job retryJob = m_active->job;
            retryJob.forceNoPrecompiledFmt = true;
            m_active.reset();
            if (!m_pendingDraft)
                m_pendingDraft = std::move(retryJob);
            startNext();
            emit stateChanged();
            return;
        }

        // Dopo una compilazione Draft riuscita senza formato, prepara il formato precompilato in background
        if (po.result.ok && po.result.kind == CompileResult::Draft && !m_active->usedPrecompiledFmt &&
            !m_active->preambleHash.isEmpty() && !m_active->preambleBytes.isEmpty()) {
            schedulePreambleFormatBuild(m_active->preambleHash, m_active->preambleBytes);
        }

        finishActive(po.result);
    });
    watcher->setFuture(QtConcurrent::run(&m_pool, [base, exitedOk, outDir, job, pdfDir, source, usedFmt,
                                                   preambleNewlines]() mutable -> PostOut {
        PostOut out;
        CompileResult r = base;
        QFile logFile(outDir + '/' + job + ".log");
        if (logFile.open(QIODevice::ReadOnly))
            r.log = QString::fromUtf8(logFile.readAll());
        r.summary.errors = {};
        LogSummary parsed = LogParser::parse(r.log, source);
        parsed.warnings = base.summary.warnings + parsed.warnings;
        r.summary = parsed;

        // Se -fmt è fallito per incompatibilità del formato (o senza errore chiaro nel corpo), ripiega su pdflatex standard!
        if (usedFmt && !exitedOk) {
            const bool fmtErr = r.log.isEmpty() ||
                                r.log.contains(QLatin1String("Fatal format file error")) ||
                                r.log.contains(QLatin1String("can't find the format file")) ||
                                r.log.contains(QLatin1String("format file"));
            bool hasBodyError = false;
            for (const auto &err : r.summary.errors) {
                if (err.line > preambleNewlines) {
                    hasBodyError = true;
                    break;
                }
            }
            if (fmtErr || !hasBodyError) {
                out.result = r;
                out.needsFallbackRetry = true;
                return out;
            }
        }

        const QString pdf = outDir + '/' + job + ".pdf";
        if (exitedOk && QFileInfo::exists(pdf) && QFileInfo(pdf).size() > 0) {
            QDir().mkpath(pdfDir);
            const QString tag = QStringLiteral("%1-%2").arg(r.kind == CompileResult::Full ? "full" : "draft").arg(r.rev);
            const QString dst = pdfDir + "/rev-" + tag + ".pdf";
            QFile::remove(dst);
            // In Draft sposta atomicamente il PDF (zero copia byte); in Full copia per latexmk
            const bool moved = (r.kind == CompileResult::Draft) ? (QFile::rename(pdf, dst) || QFile::copy(pdf, dst))
                                                                : QFile::copy(pdf, dst);
            if (moved) {
                r.ok = true;
                r.pdfPath = dst;
                const QString sync = outDir + '/' + job + ".synctex.gz";
                if (QFileInfo::exists(sync)) {
                    const QString syncDst = pdfDir + "/rev-" + tag + ".synctex.gz";
                    QFile::remove(syncDst);
                    const bool syncMoved = (r.kind == CompileResult::Draft)
                                               ? (QFile::rename(sync, syncDst) || QFile::copy(sync, syncDst))
                                               : QFile::copy(sync, syncDst);
                    if (syncMoved)
                        r.synctexPath = syncDst;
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
        out.result = r;
        return out;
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
