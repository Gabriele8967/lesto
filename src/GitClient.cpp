#include "GitClient.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QUuid>

GitClient::GitClient(QObject *parent) : QObject(parent)
{
    m_gitExe = QStandardPaths::findExecutable(QStringLiteral("git"));
    m_refreshTimer.setSingleShot(true);
    connect(&m_refreshTimer, &QTimer::timeout, this, &GitClient::refreshStatusNow);
}

GitClient::~GitClient()
{
    m_refreshTimer.stop();
    const auto procs = findChildren<QProcess *>();
    for (QProcess *p : procs) {
        p->disconnect(this);
        if (p->state() != QProcess::NotRunning) {
            p->setParent(nullptr);
            connect(p, &QProcess::finished, p, &QObject::deleteLater);
            p->kill();
        }
    }
}

static bool hasDotGitUpward(const QString &dirPath)
{
    if (dirPath.isEmpty())
        return false;
    QDir d(dirPath);
    for (int depth = 0; depth < 32; ++depth) {
        if (QFileInfo::exists(d.filePath(QStringLiteral(".git"))))
            return true;
        if (!d.cdUp())
            break;
    }
    return false;
}

static QString stripSingleTrailingLf(QString s)
{
    // #16: su Linux `git rev-parse --show-toplevel` termina con un solo '\n'; rimuovere SOLO quello
    // preserva sia spazi finali sia eventuali '\n' reali appartenenti al nome della directory.
    if (s.endsWith(QLatin1Char('\n')))
        s.chop(1);
    return s;
}

static QStringList parseLinesPreserveSpaces(const QString &text)
{
    QStringList out;
    const QStringList raw = text.split(QLatin1Char('\n'));
    for (QString line : raw) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        if (!line.isEmpty())
            out << line;
    }
    return out;
}

void GitClient::setContext(quint64 projectId, const QString &dirPath, bool trusted)
{
    const QString normDir = dirPath.isEmpty() ? QString() : QDir(dirPath).absolutePath();
    // N10: aggiornamento idempotente — se progetto, directory e fiducia sono identici non annullare
    // né coda di scrittura né commit pendenti!
    if (projectId == m_projectId && normDir == m_repoDir && trusted == m_trusted)
        return;

    m_refreshTimer.stop();
    // #14: incrementa repoGen e svuota la coda di scrittura pendente così nessuna operazione
    // in volo del vecchio repository può applicarsi o emettere eventi sul nuovo!
    ++m_repoGen;
    m_writeQueue.clear();
    m_statusInFlight = false;
    m_statusQueued = false;

    m_projectId = projectId;
    m_trusted = trusted;
    m_repoDir = normDir;
    m_workTreeRoot.clear();
    m_workTreeResolved = false;
    m_lastStatus = GitStatusSnapshot{};
    m_lastStatus.repoGen = m_repoGen;
    m_lastStatus.gitAvailable = !m_gitExe.isEmpty();

    if (m_repoDir.isEmpty()) {
        emit statusUpdated(m_lastStatus);
        return;
    }
    if (!m_trusted) {
        // I9 (#4): MAI avviare `git` (né core.fsmonitor) in un progetto non attendibile!
        // Esegue solo un controllo passivo sul filesystem per rilevare `.git`.
        m_lastStatus.untrustedRepoDetected = hasDotGitUpward(m_repoDir);
        emit statusUpdated(m_lastStatus);
        return;
    }
    refreshStatusNow();
}

void GitClient::setRepositoryDir(const QString &dirPath)
{
    setContext(0, dirPath, true);
}

void GitClient::scheduleRefresh(int delayMs)
{
    if (m_repoDir.isEmpty() || !m_trusted)
        return;
    m_refreshTimer.start(delayMs);
}

void GitClient::runGitAsync(const QString &cwd,
                            const QStringList &args,
                            DoneCallback cb,
                            const QList<QPair<QString, QString>> &extraConfig)
{
    if (m_gitExe.isEmpty()) {
        cb({false, 127, {}, tr("Git non trovato nel sistema.")});
        return;
    }
    auto *p = new QProcess(this);
    p->setWorkingDirectory(cwd);
    p->setProgram(m_gitExe);
    QStringList fullArgs;
    fullArgs << QStringLiteral("-c") << QStringLiteral("core.pager=cat");
    fullArgs << args;
    p->setArguments(fullArgs);

    // Usa il gestore di credenziali di sistema senza bloccarsi su prompt da terminale
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    if (!extraConfig.isEmpty()) {
        bool okCount = false;
        int baseIdx = env.value(QStringLiteral("GIT_CONFIG_COUNT")).toInt(&okCount);
        if (!okCount || baseIdx < 0)
            baseIdx = 0;
        for (const auto &kv : extraConfig) {
            env.insert(QStringLiteral("GIT_CONFIG_KEY_%1").arg(baseIdx), kv.first);
            env.insert(QStringLiteral("GIT_CONFIG_VALUE_%1").arg(baseIdx), kv.second);
            ++baseIdx;
        }
        env.insert(QStringLiteral("GIT_CONFIG_COUNT"), QString::number(baseIdx));
    }
    p->setProcessEnvironment(env);

    connect(p, &QProcess::finished, this, [p, cb = std::move(cb)](int code, QProcess::ExitStatus st) {
        GitCommandResult r;
        r.exitCode = code;
        r.ok = (st == QProcess::NormalExit && code == 0);
        r.stdoutText = QString::fromUtf8(p->readAllStandardOutput());
        r.stderrText = QString::fromUtf8(p->readAllStandardError());
        p->deleteLater();
        cb(r);
    });
    connect(p, &QProcess::errorOccurred, this, [p](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            p->deleteLater();
    });
    p->start();
}

void GitClient::enqueueWrite(std::function<void(std::function<void()>)> task)
{
    m_writeQueue.enqueue(std::move(task));
    if (!m_writeActive)
        drainWriteQueue();
}

void GitClient::drainWriteQueue()
{
    if (m_writeActive)
        return;
    if (m_writeQueue.isEmpty()) {
        refreshStatusNow();
        return;
    }
    m_writeActive = true;
    auto task = m_writeQueue.dequeue();
    task([this] {
        m_writeActive = false;
        drainWriteQueue();
    });
}

GitStatusSnapshot GitClient::parsePorcelainV2(const QByteArray &raw, const QString &repoRoot)
{
    GitStatusSnapshot snap;
    snap.isRepo = true;
    snap.repoRoot = repoRoot;

    const QList<QByteArray> entries = raw.split('\0');
    for (int i = 0; i < entries.size(); ++i) {
        const QByteArray &e = entries.at(i);
        if (e.isEmpty())
            continue;
        if (e.startsWith("# ")) {
            const QString line = QString::fromUtf8(e);
            if (line.startsWith(QLatin1String("# branch.head "))) {
                snap.branch = line.mid(14).trimmed();
                if (snap.branch == QLatin1String("(detached)"))
                    snap.branch = QStringLiteral("HEAD scollegato");
            } else if (line.startsWith(QLatin1String("# branch.oid "))) {
                if (line.mid(13).trimmed() == QLatin1String("(initial)"))
                    snap.unbornHead = true;
            } else if (line.startsWith(QLatin1String("# branch.upstream "))) {
                snap.upstream = line.mid(18).trimmed();
            } else if (line.startsWith(QLatin1String("# branch.ab "))) {
                const QStringList parts = line.mid(12).trimmed().split(' ', Qt::SkipEmptyParts);
                for (const QString &p : parts) {
                    if (p.startsWith('+'))
                        snap.ahead = p.mid(1).toInt();
                    else if (p.startsWith('-'))
                        snap.behind = p.mid(1).toInt();
                }
            }
            continue;
        }

        if (e.startsWith("? ")) {
            GitFileEntry fe;
            fe.relPath = QString::fromUtf8(e.mid(2));
            fe.untracked = true;
            fe.indexStatus = '?';
            fe.workTreeStatus = '?';
            snap.files.push_back(fe);
            continue;
        }

        if (e.startsWith("1 ") && e.size() > 4) {
            // 1 <XY> <sub> <mH> <mI> <mW> <hH> <hI> <path>
            int spaceCount = 0;
            int pathStart = -1;
            for (int k = 0; k < e.size(); ++k) {
                if (e.at(k) == ' ') {
                    if (++spaceCount == 8) {
                        pathStart = k + 1;
                        break;
                    }
                }
            }
            if (pathStart > 0) {
                GitFileEntry fe;
                fe.indexStatus = QChar(e.at(2));
                fe.workTreeStatus = QChar(e.at(3));
                fe.relPath = QString::fromUtf8(e.mid(pathStart));
                snap.files.push_back(fe);
            }
            continue;
        }

        if (e.startsWith("2 ") && e.size() > 4) {
            // 2 <XY> <sub> <mH> <mI> <mW> <hH> <hI> <X><score> <path>\0<origPath>
            int spaceCount = 0;
            int pathStart = -1;
            for (int k = 0; k < e.size(); ++k) {
                if (e.at(k) == ' ') {
                    if (++spaceCount == 9) {
                        pathStart = k + 1;
                        break;
                    }
                }
            }
            if (pathStart > 0) {
                GitFileEntry fe;
                fe.indexStatus = QChar(e.at(2));
                fe.workTreeStatus = QChar(e.at(3));
                fe.relPath = QString::fromUtf8(e.mid(pathStart));
                if (i + 1 < entries.size())
                    fe.origPath = QString::fromUtf8(entries.at(++i));
                snap.files.push_back(fe);
            }
            continue;
        }

        if (e.startsWith("u ") && e.size() > 4) {
            // Unmerged: u <XY> <sub> <m1> <m2> <m3> <mW> <h1> <h2> <h3> <path>
            int spaceCount = 0;
            int pathStart = -1;
            for (int k = 0; k < e.size(); ++k) {
                if (e.at(k) == ' ') {
                    if (++spaceCount == 10) {
                        pathStart = k + 1;
                        break;
                    }
                }
            }
            if (pathStart > 0) {
                GitFileEntry fe;
                fe.indexStatus = QChar(e.at(2));
                fe.workTreeStatus = QChar(e.at(3));
                fe.unmerged = true;
                fe.relPath = QString::fromUtf8(e.mid(pathStart));
                snap.files.push_back(fe);
            }
        }
    }
    return snap;
}

QStringList GitClient::parseCheckoutConflictFiles(const QString &stderrText)
{
    QStringList files;
    bool collecting = false;
    for (const QString &raw : stderrText.split('\n')) {
        if (raw.contains(QLatin1String("overwritten by checkout")) ||
            raw.contains(QLatin1String("overwritten by merge")) ||
            raw.contains(QLatin1String("would be overwritten"))) {
            collecting = true;
            continue;
        }
        if (collecting) {
            if (raw.startsWith('\t')) {
                files << raw.trimmed();
            } else if (!raw.trimmed().isEmpty()) {
                collecting = false;
            }
        }
    }
    return files;
}

void GitClient::refreshStatusNow()
{
    if (m_repoDir.isEmpty() || !m_trusted)
        return;
    if (m_statusInFlight) {
        m_statusQueued = true;
        return;
    }
    m_statusInFlight = true;
    m_statusQueued = false;

    const quint64 gen = m_repoGen;
    const QString cwd = m_repoDir;
    if (m_gitExe.isEmpty()) {
        m_statusInFlight = false;
        m_lastStatus = GitStatusSnapshot{};
        m_lastStatus.repoGen = gen;
        m_lastStatus.gitAvailable = false;
        emit statusUpdated(m_lastStatus);
        return;
    }

    // #16: risolve una sola volta la vera radice del worktree (`rev-parse --show-toplevel`)
    // rimuovendo SOLO i terminatori \r/\n (mai spazi finali del nome cartella!).
    if (!m_workTreeResolved) {
        runGitAsync(cwd, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")},
                    [this, gen](const GitCommandResult &r) {
                        if (gen != m_repoGen)
                            return;
                        const QString rawRoot = stripSingleTrailingLf(r.stdoutText);
                        if (r.ok && !rawRoot.isEmpty()) {
                            m_workTreeRoot = QDir(rawRoot).absolutePath();
                            m_workTreeResolved = true;
                            runStatusWithWorkTree(gen, m_workTreeRoot);
                        } else {
                            m_statusInFlight = false;
                            m_workTreeRoot.clear();
                            m_workTreeResolved = false;
                            m_lastStatus = GitStatusSnapshot{};
                            m_lastStatus.repoGen = gen;
                            m_lastStatus.isRepo = false;
                            m_lastStatus.error = r.stderrText.trimmed();
                            emit statusUpdated(m_lastStatus);
                            if (m_statusQueued)
                                refreshStatusNow();
                        }
                    });
        return;
    }

    runStatusWithWorkTree(gen, m_workTreeRoot);
}

void GitClient::runStatusWithWorkTree(quint64 gen, const QString &workTree)
{
    // Lettura diretta con --porcelain=v2 --branch -z (spec §5): veloce e non contatta il remoto!
    auto *p = new QProcess(this);
    p->setWorkingDirectory(workTree);
    p->setProgram(m_gitExe);
    p->setArguments({QStringLiteral("--no-optional-locks"), QStringLiteral("status"),
                     QStringLiteral("--porcelain=v2"), QStringLiteral("--branch"), QStringLiteral("-z")});
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    p->setProcessEnvironment(env);

    connect(p, &QProcess::finished, this, [this, p, gen, workTree](int code, QProcess::ExitStatus st) {
        const QByteArray out = p->readAllStandardOutput();
        const QString err = QString::fromUtf8(p->readAllStandardError());
        p->deleteLater();

        if (gen != m_repoGen)
            return;
        m_statusInFlight = false;
        if (st == QProcess::NormalExit && code == 0) {
            m_lastStatus = parsePorcelainV2(out, workTree);
            m_lastStatus.repoGen = gen;
            m_lastStatus.workTreeRoot = workTree;
        } else {
            m_workTreeResolved = false;
            m_workTreeRoot.clear();
            m_lastStatus = GitStatusSnapshot{};
            m_lastStatus.repoGen = gen;
            m_lastStatus.isRepo = false;
            m_lastStatus.error = err.trimmed();
        }
        emit statusUpdated(m_lastStatus);
        if (m_statusQueued)
            refreshStatusNow();
    });
    p->start();
}

void GitClient::requestFileDiff(const QString &relPath, bool untracked)
{
    if (m_repoDir.isEmpty() || relPath.isEmpty() || !m_trusted)
        return;

    const quint64 gen = m_repoGen;
    const QString wt = workTreeRoot();
    if (untracked) {
        QFile f(QDir(wt).filePath(relPath));
        QString fakeDiff;
        if (f.open(QIODevice::ReadOnly)) {
            const QByteArray data = f.read(512 * 1024);
            if (data.contains('\0')) {
                fakeDiff = tr("(File binario non tracciato)");
            } else {
                QStringList lines = QString::fromUtf8(data).split('\n');
                QStringList out;
                out << QStringLiteral("+++ b/") + relPath;
                out << QStringLiteral("@@ -0,0 +1,%1 @@").arg(lines.size());
                for (const QString &l : lines)
                    out << '+' + l;
                fakeDiff = out.join('\n');
            }
        }
        emit fileDiffReady(relPath, {}, fakeDiff);
        return;
    }

    auto state = std::make_shared<std::pair<QString, QString>>();
    auto remaining = std::make_shared<int>(2);
    auto finish = [this, gen, relPath, state, remaining] {
        if (--(*remaining) == 0 && gen == m_repoGen)
            emit fileDiffReady(relPath, state->first, state->second);
    };

    // #16, #17: esegue in `workTreeRoot` con `--literal-pathspecs`, `--no-ext-diff`, `--no-textconv`
    runGitAsync(wt, {QStringLiteral("--literal-pathspecs"), QStringLiteral("diff"),
                     QStringLiteral("--no-ext-diff"), QStringLiteral("--no-textconv"),
                     QStringLiteral("--cached"), QStringLiteral("--no-color"),
                     QStringLiteral("--"), relPath},
                [state, finish](const GitCommandResult &r) {
                    state->first = r.stdoutText;
                    finish();
                });
    runGitAsync(wt, {QStringLiteral("--literal-pathspecs"), QStringLiteral("diff"),
                     QStringLiteral("--no-ext-diff"), QStringLiteral("--no-textconv"),
                     QStringLiteral("--no-color"), QStringLiteral("--"), relPath},
                [state, finish](const GitCommandResult &r) {
                    state->second = r.stdoutText;
                    finish();
                });
}

void GitClient::initRepository()
{
    if (m_repoDir.isEmpty() || !m_trusted)
        return;
    const quint64 gen = m_repoGen;
    enqueueWrite([this, gen, dir = m_repoDir](std::function<void()> done) {
        if (gen != m_repoGen) {
            done();
            return;
        }
        runGitAsync(dir, {QStringLiteral("init")}, [this, gen, done](const GitCommandResult &r) {
            if (gen == m_repoGen) {
                m_workTreeResolved = false;
                emit operationFinished(tr("Inizializza"), r.ok,
                                       r.ok ? tr("Repository Git inizializzato.") : r.stderrText.trimmed());
                refreshStatusNow();
            }
            done();
        });
    });
}

void GitClient::cloneRepository(const QString &url, const QString &destDir)
{
    if (url.trimmed().isEmpty() || destDir.trimmed().isEmpty())
        return;
    const QString parentDir = QFileInfo(destDir).absolutePath();
    QDir().mkpath(parentDir);
    enqueueWrite([this, url, destDir, parentDir](std::function<void()> done) {
        // #22: `--` impedisce che URL inizianti con `-` (`--upload-pack=...`) vengano interpretati come opzioni,
        // e disattiva hook e protocollo ext durante il clone.
        runGitAsync(parentDir,
                    {QStringLiteral("-c"), QStringLiteral("core.hooksPath=/dev/null"),
                     QStringLiteral("-c"), QStringLiteral("protocol.ext.allow=never"),
                     QStringLiteral("clone"), QStringLiteral("--"), url, destDir},
                    [this, destDir, done](const GitCommandResult &r) {
                        emit operationFinished(tr("Clona"), r.ok,
                                               r.ok ? tr("Repository clonato in %1").arg(destDir)
                                                    : r.stderrText.trimmed());
                        if (r.ok)
                            emit repositoryCloned(destDir);
                        done();
                    });
    });
}

void GitClient::stageFile(const QString &relPath)
{
    if (m_repoDir.isEmpty() || relPath.isEmpty() || !m_trusted)
        return;
    const quint64 gen = m_repoGen;
    const QString wt = workTreeRoot();
    enqueueWrite([this, gen, wt, relPath](std::function<void()> done) {
        if (gen != m_repoGen) {
            done();
            return;
        }
        // #16, #17: `workTreeRoot` come cwd + `--literal-pathspecs` così `foo[1].c` non espande mai glob!
        runGitAsync(wt, {QStringLiteral("--literal-pathspecs"), QStringLiteral("add"), QStringLiteral("--"), relPath},
                    [this, gen, done](const GitCommandResult &r) {
                        if (gen == m_repoGen && !r.ok)
                            emit operationFinished(tr("Prepara file"), false, r.stderrText.trimmed());
                        done();
                    });
    });
}

void GitClient::unstageFile(const QString &relPath)
{
    if (m_repoDir.isEmpty() || relPath.isEmpty() || !m_trusted)
        return;
    const quint64 gen = m_repoGen;
    const QString wt = workTreeRoot();
    const bool unborn = m_lastStatus.unbornHead;
    enqueueWrite([this, gen, wt, relPath, unborn](std::function<void()> done) {
        if (gen != m_repoGen) {
            done();
            return;
        }
        const QStringList args =
            unborn ? QStringList{QStringLiteral("--literal-pathspecs"), QStringLiteral("rm"),
                                 QStringLiteral("--cached"), QStringLiteral("--"), relPath}
                   : QStringList{QStringLiteral("--literal-pathspecs"), QStringLiteral("reset"),
                                 QStringLiteral("-q"), QStringLiteral("HEAD"), QStringLiteral("--"), relPath};
        runGitAsync(wt, args, [this, gen, done](const GitCommandResult &r) {
            if (gen == m_repoGen && !r.ok)
                emit operationFinished(tr("Rimuovi dall'indice"), false, r.stderrText.trimmed());
            done();
        });
    });
}

void GitClient::commitStaged(const QString &message)
{
    if (m_repoDir.isEmpty() || message.trimmed().isEmpty() || !m_trusted)
        return;
    const quint64 gen = m_repoGen;
    const QString wt = workTreeRoot();
    enqueueWrite([this, gen, wt, msg = message.trimmed()](std::function<void()> done) {
        if (gen != m_repoGen) {
            done();
            return;
        }
        runGitAsync(wt, {QStringLiteral("commit"), QStringLiteral("-m"), msg}, [this, gen, done](const GitCommandResult &r) {
            if (gen == m_repoGen) {
                const QString info = r.ok ? r.stdoutText.section('\n', 0, 0).trimmed() : r.stderrText.trimmed();
                emit operationFinished(tr("Commit locale"), r.ok, info);
                refreshStatusNow();
            }
            done();
        });
    });
}

void GitClient::resolvePushTarget(std::function<void(const GitPushTarget &)> cb)
{
    if (m_repoDir.isEmpty() || !m_trusted || !m_lastStatus.isRepo) {
        cb({false, {}, {}, {}, {}, {}, false, tr("Repository Git non attivo.")});
        return;
    }
    const QString branch = m_lastStatus.branch;
    if (branch.isEmpty() || branch == QLatin1String("HEAD scollegato")) {
        cb({false, {}, {}, {}, {}, {}, false, tr("Impossibile pubblicare da HEAD scollegato: crea o attiva un ramo.")});
        return;
    }

    const quint64 gen = m_repoGen;
    const QString wt = workTreeRoot();
    const bool noUpstream = m_lastStatus.upstream.isEmpty();

    auto finishWithRemote = [this, gen, wt, branch, noUpstream, cb](const QString &remote, const QString &remoteBranch) {
        if (gen != m_repoGen)
            return;
        const QString effRemote = remote.isEmpty() ? QStringLiteral("origin") : remote;
        const QString effRemBranch = remoteBranch.isEmpty() ? branch : remoteBranch;
        // #15: interroga TUTTE le URL effettive di push (`--push --all`), mai il solo URL di fetch!
        runGitAsync(wt, {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("--push"),
                         QStringLiteral("--all"), effRemote},
                    [this, gen, effRemote, branch, effRemBranch, noUpstream, cb](const GitCommandResult &ur) {
                        if (gen != m_repoGen)
                            return;
                        GitPushTarget t;
                        t.localBranch = branch;
                        t.remote = effRemote;
                        t.remoteBranch = effRemBranch;
                        t.setUpstream = noUpstream;
                        const QStringList urls = parseLinesPreserveSpaces(ur.stdoutText);
                        if (ur.ok && !urls.isEmpty()) {
                            t.ok = true;
                            t.pushUrls = urls;
                            t.remoteUrl = urls.join(QStringLiteral("\n"));
                        } else {
                            t.ok = false;
                            t.error = tr("Remoto «%1» non configurato.").arg(effRemote);
                        }
                        cb(t);
                    });
    };

    // #15: interroga la risoluzione reale di Git (`@{push}` -> `branch.<cur>.pushRemote` -> `remote.pushDefault` -> `branch.<cur>.remote` -> `origin`)
    runGitAsync(wt, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("--symbolic-full-name"),
                     QStringLiteral("@{push}")},
                [this, gen, wt, branch, finishWithRemote](const GitCommandResult &pr) {
                    if (gen != m_repoGen)
                        return;
                    const QString pushRef = pr.stdoutText.trimmed();
                    if (pr.ok && pushRef.contains(QLatin1Char('/'))) {
                        const int slash = pushRef.indexOf(QLatin1Char('/'));
                        finishWithRemote(pushRef.left(slash), pushRef.mid(slash + 1));
                        return;
                    }
                    // Controlla branch.<cur>.pushRemote, poi remote.pushDefault, poi branch.<cur>.remote
                    runGitAsync(wt, {QStringLiteral("config"), QStringLiteral("--get"),
                                     QStringLiteral("branch.%1.pushRemote").arg(branch)},
                                [this, gen, wt, branch, finishWithRemote](const GitCommandResult &r1) {
                                    if (gen != m_repoGen)
                                        return;
                                    if (r1.ok && !r1.stdoutText.trimmed().isEmpty()) {
                                        finishWithRemote(r1.stdoutText.trimmed(), branch);
                                        return;
                                    }
                                    runGitAsync(wt, {QStringLiteral("config"), QStringLiteral("--get"),
                                                     QStringLiteral("remote.pushDefault")},
                                                [this, gen, wt, branch, finishWithRemote](const GitCommandResult &r2) {
                                                    if (gen != m_repoGen)
                                                        return;
                                                    if (r2.ok && !r2.stdoutText.trimmed().isEmpty()) {
                                                        finishWithRemote(r2.stdoutText.trimmed(), branch);
                                                        return;
                                                    }
                                                    runGitAsync(wt, {QStringLiteral("config"), QStringLiteral("--get"),
                                                                     QStringLiteral("branch.%1.remote").arg(branch)},
                                                                [this, gen, branch, finishWithRemote](const GitCommandResult &r3) {
                                                                    if (gen != m_repoGen)
                                                                        return;
                                                                    finishWithRemote(r3.ok ? r3.stdoutText.trimmed() : QString(), branch);
                                                                });
                                                });
                                });
                });
}

void GitClient::pushResolved(const GitPushTarget &target)
{
    if (m_repoDir.isEmpty() || !m_trusted || !target.ok || target.remote.isEmpty() || target.localBranch.isEmpty())
        return;
    const quint64 gen = m_repoGen;
    const QString wt = workTreeRoot();
    const QString remBranch = target.remoteBranch.isEmpty() ? target.localBranch : target.remoteBranch;
    const QString refspec = QStringLiteral("refs/heads/%1:refs/heads/%2").arg(target.localBranch, remBranch);

    // #15: MAI push forzato (--force) e MAI passare il solo nome del remoto quando abbiamo le pushUrl confermate!
    // Spinge direttamente alle singole URL confermate dall'utente con refspec esplicito (elimina TOCTOU su .git/config),
    // gestendo separatamente l'aggiornamento dell'upstream e gli eventuali successi parziali.
    enqueueWrite([this, gen, wt, remote = target.remote, localBranch = target.localBranch, remBranch,
                  confirmedUrls = target.pushUrls, refspec, setUp = target.setUpstream](std::function<void()> done) {
        if (gen != m_repoGen) {
            done();
            return;
        }
        if (confirmedUrls.isEmpty()) {
            QStringList args{QStringLiteral("push")};
            if (setUp)
                args << QStringLiteral("-u");
            args << QStringLiteral("--") << remote << refspec;
            runGitAsync(wt, args, [this, gen, done](const GitCommandResult &r) {
                if (gen == m_repoGen) {
                    const QString msg = (r.stderrText + '\n' + r.stdoutText).trimmed();
                    emit pushFinished(r.ok, r.ok ? tr("Pubblicazione riuscita.") : msg);
                    refreshStatusNow();
                }
                done();
            });
            return;
        }

        struct PushBatchState {
            QStringList urls;
            QString pushedSha;
            QString shaRefspec;
            int nextIndex = 0;
            QStringList succeededUrls;
            QStringList failedDetails;
        };
        auto st = std::make_shared<PushBatchState>();
        st->urls = confirmedUrls;

        auto finishBatch = [this, gen, wt, remote, localBranch, remBranch, setUp, st, done]() {
            if (gen != m_repoGen) {
                done();
                return;
            }
            if (!st->failedDetails.isEmpty()) {
                QString msg;
                if (!st->succeededUrls.isEmpty()) {
                    msg = tr("Pubblicazione parziale: riuscita su %1, fallita su:\n%2")
                              .arg(st->succeededUrls.join(QStringLiteral(", ")),
                                   st->failedDetails.join(QStringLiteral("\n")));
                } else {
                    msg = st->failedDetails.join(QStringLiteral("\n"));
                }
                emit pushFinished(false, msg);
                refreshStatusNow();
                done();
                return;
            }
            // Tutte le URL confermate sono riuscite: aggiorna il ref remoto locale all'esatto commit pushato
            // (mai rileggendo il ramo locale, che può essere avanzato nel frattempo!) e controlla gli errori.
            auto finalize = [this, gen, done](bool ok, const QString &msg) {
                if (gen == m_repoGen) {
                    emit pushFinished(ok, msg);
                    refreshStatusNow();
                }
                done();
            };
            runGitAsync(
                wt,
                {QStringLiteral("update-ref"), QStringLiteral("refs/remotes/%1/%2").arg(remote, remBranch),
                 st->pushedSha},
                [this, gen, wt, remote, localBranch, remBranch, setUp, finalize](const GitCommandResult &ur) {
                    if (gen != m_repoGen) {
                        finalize(false, QString());
                        return;
                    }
                    if (!ur.ok) {
                        const QString detail = (ur.stderrText + '\n' + ur.stdoutText).trimmed();
                        finalize(false, tr("Pubblicato sul remoto, ma impossibile aggiornare il riferimento locale: %1")
                                            .arg(detail));
                        return;
                    }
                    if (!setUp) {
                        finalize(true, tr("Pubblicazione riuscita."));
                        return;
                    }
                    runGitAsync(
                        wt,
                        {QStringLiteral("branch"), QStringLiteral("--set-upstream-to=%1/%2").arg(remote, remBranch),
                         localBranch},
                        [finalize](const GitCommandResult &br) {
                            if (!br.ok) {
                                const QString detail = (br.stderrText + '\n' + br.stdoutText).trimmed();
                                finalize(false,
                                         tr("Pubblicato sul remoto, ma impossibile impostare il ramo di tracciamento: %1")
                                             .arg(detail));
                                return;
                            }
                            finalize(true, tr("Pubblicazione riuscita."));
                        });
                });
        };

        auto step = std::make_shared<std::function<void()>>();
        *step = [this, gen, wt, st, finishBatch, step]() {
            if (gen != m_repoGen) {
                finishBatch();
                return;
            }
            if (st->nextIndex >= st->urls.size()) {
                finishBatch();
                return;
            }
            const QString url = st->urls.at(st->nextIndex++);
            // #15: blocca QUALSIASI regola url.*.insteadOf / url.*.pushInsteadOf aggiunta dopo la conferma
            // vincolando un prefisso nonce irripetibile all'URL esatta confermata (Git applica la riscrittura
            // una sola volta sul prefisso più lungo, conservando credenziali, SSH e configurazione HTTP).
            const QString nonce =
                QStringLiteral("lesto-pinned-%1://").arg(QUuid::createUuid().toString(QUuid::Id128));
            const QList<QPair<QString, QString>> pinCfg{
                {QStringLiteral("url.%1.pushInsteadOf").arg(url), nonce},
                {QStringLiteral("url.%1.insteadOf").arg(url), nonce},
            };
            runGitAsync(wt, {QStringLiteral("push"), QStringLiteral("--"), nonce, st->shaRefspec},
                        [st, url, step](const GitCommandResult &r) {
                            if (r.ok) {
                                st->succeededUrls << url;
                            } else {
                                const QString detail = (r.stderrText + '\n' + r.stdoutText).trimmed();
                                st->failedDetails << QStringLiteral("%1: %2").arg(url, detail);
                            }
                            (*step)();
                        },
                        pinCfg);
        };

        // Cattura l'OID esatto del commit UNA volta prima di spingere verso una o più URL
        runGitAsync(wt, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                         QStringLiteral("refs/heads/%1^{commit}").arg(localBranch)},
                    [this, gen, remBranch, st, step, done](const GitCommandResult &rr) {
                        if (gen != m_repoGen) {
                            done();
                            return;
                        }
                        const QString sha = rr.stdoutText.trimmed();
                        if (!rr.ok || sha.isEmpty()) {
                            const QString detail = (rr.stderrText + '\n' + rr.stdoutText).trimmed();
                            emit pushFinished(false,
                                              tr("Impossibile risolvere il commit locale da pubblicare: %1").arg(detail));
                            refreshStatusNow();
                            done();
                            return;
                        }
                        st->pushedSha = sha;
                        st->shaRefspec = QStringLiteral("%1:refs/heads/%2").arg(sha, remBranch);
                        (*step)();
                    });
    });
}

void GitClient::pushExplicit(const QString &remote, const QString &branch)
{
    if (m_repoDir.isEmpty() || !m_trusted)
        return;
    if (!remote.isEmpty() && !branch.isEmpty()) {
        GitPushTarget t;
        t.ok = true;
        t.remote = remote;
        t.localBranch = branch;
        t.remoteBranch = branch;
        t.setUpstream = true;
        pushResolved(t);
        return;
    }
    resolvePushTarget([this](const GitPushTarget &t) {
        if (t.ok)
            pushResolved(t);
        else
            emit pushFinished(false, t.error);
    });
}

void GitClient::updateFastForward()
{
    if (m_repoDir.isEmpty() || !m_trusted)
        return;
    const quint64 gen = m_repoGen;
    const QString wt = workTreeRoot();
    enqueueWrite([this, gen, wt](std::function<void()> done) {
        if (gen != m_repoGen) {
            done();
            return;
        }
        // 1) Fetch remoto
        runGitAsync(wt, {QStringLiteral("fetch"), QStringLiteral("--prune")}, [this, gen, wt, done](const GitCommandResult &fr) {
            if (gen != m_repoGen) {
                done();
                return;
            }
            if (!fr.ok) {
                emit updateFinished(UpdateOutcome::Error, fr.stderrText.trimmed());
                done();
                return;
            }
            // 2) Avanza SOLO se fast-forward possibile; se i rami divergono conserva lo stato!
            runGitAsync(wt, {QStringLiteral("merge"), QStringLiteral("--ff-only"), QStringLiteral("@{u}")},
                        [this, gen, done](const GitCommandResult &mr) {
                            if (gen == m_repoGen) {
                                if (mr.ok) {
                                    const bool already = mr.stdoutText.contains(QLatin1String("Already up to date"));
                                    emit updateFinished(already ? UpdateOutcome::UpToDate : UpdateOutcome::FastForwarded,
                                                        already ? tr("Il ramo è già aggiornato.")
                                                                : tr("Aggiornamento fast-forward completato."));
                                } else if (mr.stderrText.contains(QLatin1String("no upstream")) ||
                                           mr.stderrText.contains(QLatin1String("no tracking"))) {
                                    emit updateFinished(UpdateOutcome::NoUpstream,
                                                        tr("Questo ramo non ha un ramo remoto collegato: usa Pubblica per impostarlo."));
                                } else if (mr.stderrText.contains(QLatin1String("Not possible to fast-forward")) ||
                                           mr.stderrText.contains(QLatin1String("diverged"))) {
                                    emit updateFinished(
                                        UpdateOutcome::Diverged,
                                        tr("I rami locale e remoto divergono: nessuna modifica è stata toccata.\n"
                                           "Opzioni dal terminale: 'git rebase @{u}' per riapplicare i commit locali "
                                           "oppure 'git merge @{u}' per creare un commit di unione."));
                                } else {
                                    emit updateFinished(UpdateOutcome::Error, mr.stderrText.trimmed());
                                }
                                refreshStatusNow();
                            }
                            done();
                        });
        });
    });
}

void GitClient::listBranches()
{
    if (m_repoDir.isEmpty() || !m_trusted)
        return;
    const quint64 gen = m_repoGen;
    runGitAsync(workTreeRoot(), {QStringLiteral("branch"), QStringLiteral("--format=%(HEAD)|%(refname:short)")},
                [this, gen](const GitCommandResult &r) {
                    if (gen != m_repoGen)
                        return;
                    QStringList branches;
                    QString current;
                    if (r.ok) {
                        for (const QString &line : r.stdoutText.split('\n', Qt::SkipEmptyParts)) {
                            const QStringList p = line.split('|');
                            if (p.size() >= 2) {
                                const QString b = p.at(1).trimmed();
                                branches << b;
                                if (p.at(0).trimmed() == QLatin1String("*"))
                                    current = b;
                            }
                        }
                    }
                    emit branchesReady(branches, current);
                });
}

void GitClient::createBranch(const QString &branchName)
{
    if (m_repoDir.isEmpty() || branchName.trimmed().isEmpty() || !m_trusted)
        return;
    const quint64 gen = m_repoGen;
    const QString wt = workTreeRoot();
    enqueueWrite([this, gen, wt, b = branchName.trimmed()](std::function<void()> done) {
        if (gen != m_repoGen) {
            done();
            return;
        }
        runGitAsync(wt, {QStringLiteral("checkout"), QStringLiteral("-b"), b}, [this, gen, b, done](const GitCommandResult &r) {
            if (gen == m_repoGen) {
                emit operationFinished(tr("Nuovo ramo"), r.ok,
                                       r.ok ? tr("Creato e attivato il ramo %1.").arg(b) : r.stderrText.trimmed());
                refreshStatusNow();
            }
            done();
        });
    });
}

void GitClient::checkoutBranch(const QString &branchName)
{
    if (m_repoDir.isEmpty() || branchName.trimmed().isEmpty() || !m_trusted)
        return;
    const quint64 gen = m_repoGen;
    const QString wt = workTreeRoot();
    enqueueWrite([this, gen, wt, b = branchName.trimmed()](std::function<void()> done) {
        if (gen != m_repoGen) {
            done();
            return;
        }
        runGitAsync(wt, {QStringLiteral("checkout"), b}, [this, gen, b, done](const GitCommandResult &r) {
            if (gen == m_repoGen) {
                if (r.ok) {
                    emit operationFinished(tr("Cambia ramo"), true, tr("Passato al ramo %1.").arg(b));
                } else {
                    const QStringList conflicts = parseCheckoutConflictFiles(r.stderrText);
                    if (!conflicts.isEmpty())
                        emit checkoutConflict(b, conflicts, r.stderrText.trimmed());
                    else
                        emit operationFinished(tr("Cambia ramo"), false, r.stderrText.trimmed());
                }
                refreshStatusNow();
            }
            done();
        });
    });
}
