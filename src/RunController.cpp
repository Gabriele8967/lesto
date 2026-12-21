#include "RunController.h"

#include "BottomPanel.h"
#include "TerminalWidget.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

QString privateRunOutDir(const QString &keySource)
{
    const QByteArray h = QCryptographicHash::hash(keySource.toUtf8(), QCryptographicHash::Sha1).toHex().left(14);
    const QString d = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
                      QStringLiteral("/lesto/run-out/") + QString::fromLatin1(h);
    QDir().mkpath(d);
    return d;
}

QString formatCommand(const RunStepSpec &s)
{
    QStringList parts;
    parts << s.program;
    for (const QString &a : s.args)
        parts << (a.contains(' ') ? ('"' + a + '"') : a);
    return parts.join(' ');
}

QStringList splitCommandLine(const QString &cmd)
{
    QStringList out;
    QString cur;
    bool inSingle = false, inDouble = false;
    for (int i = 0; i < cmd.size(); ++i) {
        const QChar c = cmd.at(i);
        if (c == '\'' && !inDouble) {
            inSingle = !inSingle;
        } else if (c == '"' && !inSingle) {
            inDouble = !inDouble;
        } else if (c.isSpace() && !inSingle && !inDouble) {
            if (!cur.isEmpty()) {
                out << cur;
                cur.clear();
            }
        } else {
            cur += c;
        }
    }
    if (!cur.isEmpty())
        out << cur;
    return out;
}

} // namespace

RunController::RunController(BottomPanel *panel, QObject *parent)
    : QObject(parent), m_panel(panel), m_term(panel ? panel->runTerminal() : nullptr)
{
    if (m_term) {
        connect(m_term, &TerminalWidget::processFinished, this, &RunController::onStepFinished);
    }
}

QString RunController::detectPythonInterpreter(const QString &projectDir, const QString &langId)
{
    const QString configured = LanguageRegistry::instance().configuredTool(langId, QStringLiteral("compiler"));
    if (!configured.isEmpty())
        return configured;

    if (!projectDir.isEmpty()) {
        for (const QString &rel : {QStringLiteral(".venv/bin/python"), QStringLiteral("venv/bin/python"),
                                   QStringLiteral(".venv/bin/python3"), QStringLiteral("venv/bin/python3")}) {
            const QString cand = QDir(projectDir).filePath(rel);
            if (QFileInfo(cand).isExecutable())
                return cand;
        }
    }
    const QString sys = QStandardPaths::findExecutable(QStringLiteral("python3"));
    return sys.isEmpty() ? QStringLiteral("python3") : sys;
}

QString RunController::cmakeBuildDirForProject(const QString &projectDir)
{
    return QDir(privateRunOutDir(QDir(projectDir).absolutePath())).filePath(QStringLiteral("cmake-build"));
}

void RunController::writeCMakeFileApiQuery(const QString &buildDir)
{
    const QString queryDir = QDir(buildDir).filePath(QStringLiteral(".cmake/api/v1/query"));
    QDir().mkpath(queryDir);
    QFile q(QDir(queryDir).filePath(QStringLiteral("codemodel-v2")));
    if (!q.exists() && q.open(QIODevice::WriteOnly))
        q.close();
}

QVector<CMakeExecutableTarget> RunController::parseCMakeFileApiTargets(const QString &buildDir)
{
    QVector<CMakeExecutableTarget> out;
    const QDir replyDir(QDir(buildDir).filePath(QStringLiteral(".cmake/api/v1/reply")));
    if (!replyDir.exists())
        return out;

    const QFileInfoList indexes = replyDir.entryInfoList({QStringLiteral("index-*.json")}, QDir::Files, QDir::Name);
    if (indexes.isEmpty())
        return out;

    QFile idxFile(indexes.last().absoluteFilePath());
    if (!idxFile.open(QIODevice::ReadOnly))
        return out;
    const QJsonObject idxObj = QJsonDocument::fromJson(idxFile.readAll()).object();

    QString codemodelFile;
    for (const QJsonValue &v : idxObj.value(QStringLiteral("objects")).toArray()) {
        const QJsonObject o = v.toObject();
        if (o.value(QStringLiteral("kind")).toString() == QLatin1String("codemodel")) {
            codemodelFile = o.value(QStringLiteral("jsonFile")).toString();
            break;
        }
    }
    if (codemodelFile.isEmpty())
        return out;

    QFile cmFile(replyDir.filePath(codemodelFile));
    if (!cmFile.open(QIODevice::ReadOnly))
        return out;
    const QJsonObject cmObj = QJsonDocument::fromJson(cmFile.readAll()).object();

    QSet<QString> seenNames;
    for (const QJsonValue &cv : cmObj.value(QStringLiteral("configurations")).toArray()) {
        for (const QJsonValue &tv : cv.toObject().value(QStringLiteral("targets")).toArray()) {
            const QString targetJson = tv.toObject().value(QStringLiteral("jsonFile")).toString();
            if (targetJson.isEmpty())
                continue;
            QFile tf(replyDir.filePath(targetJson));
            if (!tf.open(QIODevice::ReadOnly))
                continue;
            const QJsonObject to = QJsonDocument::fromJson(tf.readAll()).object();
            if (to.value(QStringLiteral("type")).toString() != QLatin1String("EXECUTABLE"))
                continue;
            const QString name = to.value(QStringLiteral("name")).toString();
            if (name.isEmpty() || seenNames.contains(name))
                continue;
            seenNames.insert(name);

            QString artifactPath;
            const QJsonArray arts = to.value(QStringLiteral("artifacts")).toArray();
            if (!arts.isEmpty()) {
                const QString relArt = arts.first().toObject().value(QStringLiteral("path")).toString();
                if (!relArt.isEmpty())
                    artifactPath = QFileInfo(relArt).isAbsolute() ? relArt : QDir(buildDir).filePath(relArt);
            }
            out.push_back({name, artifactPath});
        }
    }
    return out;
}

QVector<CMakeExecutableTarget> RunController::discoverCMakeTargets(const QString &projectDir, bool allowConfigure)
{
    if (projectDir.isEmpty() || !QFileInfo::exists(QDir(projectDir).filePath(QStringLiteral("CMakeLists.txt"))))
        return {};
    const QString buildDir = cmakeBuildDirForProject(projectDir);
    auto targets = parseCMakeFileApiTargets(buildDir);
    if (!targets.isEmpty() || !allowConfigure)
        return targets;

    const QString cmake = QStandardPaths::findExecutable(QStringLiteral("cmake"));
    if (cmake.isEmpty())
        return {};
    writeCMakeFileApiQuery(buildDir);
    QProcess p;
    p.setWorkingDirectory(projectDir);
    p.start(cmake, {QStringLiteral("-S"), projectDir, QStringLiteral("-B"), buildDir});
    if (p.waitForFinished(15000) && p.exitCode() == 0)
        targets = parseCMakeFileApiTargets(buildDir);
    return targets;
}

QStringList RunController::detectProjectTargets(const QString &projectDir, const QString &langId)
{
    QStringList targets;
    if (projectDir.isEmpty())
        return targets;
    const QDir dir(projectDir);

    if (langId == QLatin1String("c") || langId == QLatin1String("cpp")) {
        targets << QStringLiteral("File corrente");
        if (QFileInfo::exists(dir.filePath(QStringLiteral("CMakeLists.txt")))) {
            const auto exeTargets = discoverCMakeTargets(projectDir, true);
            for (const auto &t : exeTargets)
                targets << QStringLiteral("CMake: ") + t.name;
        }
    } else if (langId == QLatin1String("rust")) {
        targets << QStringLiteral("File corrente (rustc)");
        QFile cargo(dir.filePath(QStringLiteral("Cargo.toml")));
        if (cargo.open(QIODevice::ReadOnly)) {
            const QString txt = QString::fromUtf8(cargo.readAll());
            targets << QStringLiteral("Cargo: predefinito");
            static const QRegularExpression binRe(QStringLiteral("\\[\\[bin\\]\\][^\\[]*name\\s*=\\s*\"([^\"]+)\""));
            for (auto it = binRe.globalMatch(txt); it.hasNext();)
                targets << QStringLiteral("Cargo --bin ") + it.next().captured(1);
            const QDir binDir(dir.filePath(QStringLiteral("src/bin")));
            if (binDir.exists()) {
                for (const QFileInfo &fi : binDir.entryInfoList({QStringLiteral("*.rs")}, QDir::Files))
                    targets << QStringLiteral("Cargo --bin ") + fi.completeBaseName();
            }
        }
    } else if (langId == QLatin1String("go")) {
        targets << QStringLiteral("File corrente");
        if (QFileInfo::exists(dir.filePath(QStringLiteral("go.mod"))))
            targets << QStringLiteral("Pacchetto corrente (go run .)");
    } else if (langId == QLatin1String("python")) {
        targets << QStringLiteral("File corrente");
        for (const QString &cand : {QStringLiteral("main.py"), QStringLiteral("app.py"), QStringLiteral("run.py")}) {
            if (QFileInfo::exists(dir.filePath(cand)))
                targets << QStringLiteral("Punto d'ingresso: ") + cand;
        }
    }
    return targets;
}

RunPlan RunController::buildPlan(const RunRequest &req)
{
    RunPlan plan;
    const auto &reg = LanguageRegistry::instance();
    const LanguageProfile *prof = reg.findById(req.languageId);
    if (!prof) {
        plan.error = tr("Profilo linguaggio sconosciuto: %1").arg(req.languageId);
        return plan;
    }

    // 1. Prepara il file (se foglio senza nome, crea copia temporanea con estensione corretta, spec §3)
    QString effectiveFile = req.filePath;
    QString effectiveDir = !req.filePath.isEmpty() ? QFileInfo(req.filePath).absolutePath()
                           : (!req.projectDir.isEmpty() ? req.projectDir : QDir::currentPath());
    const bool isScratch = req.filePath.isEmpty();
    if (isScratch) {
        const QString scratchDir =
            QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/lesto/scratch");
        QDir().mkpath(scratchDir);
        const QString ext = prof->defaultExtension.isEmpty() ? QStringLiteral(".txt") : prof->defaultExtension;
        const QString safeId = req.draftId.isEmpty() ? QStringLiteral("prova") : req.draftId;
        effectiveFile = QDir(scratchDir).filePath(QStringLiteral("prova_") + safeId.left(12) + ext);
        QSaveFile f(effectiveFile);
        if (!f.open(QIODevice::WriteOnly) || f.write(req.bufferText) < 0 || !f.commit()) {
            plan.error = tr("Impossibile creare il file temporaneo %1").arg(effectiveFile);
            return plan;
        }
        effectiveDir = scratchDir;
        plan.readsFromDisk = false;
    } else {
        plan.readsFromDisk = true;
    }

    const QFileInfo fi(effectiveFile);
    const QString outDir = privateRunOutDir(isScratch ? effectiveFile : (!req.projectDir.isEmpty() ? req.projectDir : effectiveFile));
    const QString outBinary = QDir(outDir).filePath(fi.completeBaseName() + QStringLiteral(".out"));

    const QHash<QString, QString> vars{
        {QStringLiteral("file"), effectiveFile},
        {QStringLiteral("fileDir"), effectiveDir},
        {QStringLiteral("fileBase"), fi.completeBaseName()},
        {QStringLiteral("projectDir"), req.projectDir.isEmpty() ? effectiveDir : req.projectDir},
        {QStringLiteral("outDir"), outDir},
        {QStringLiteral("outBinary"), outBinary},
    };

    plan.workingDir = effectiveDir;

    // 2. Comando personalizzato esplicito
    if (!req.customCommand.trimmed().isEmpty()) {
        const QStringList parts = splitCommandLine(req.customCommand.trimmed());
        if (!parts.isEmpty()) {
            RunStepSpec s;
            s.program = LanguageRegistry::substituteVar(parts.first(), vars);
            s.args = LanguageRegistry::substituteArgs(parts.mid(1), vars);
            s.cwd = req.projectDir.isEmpty() ? effectiveDir : req.projectDir;
            plan.steps.push_back(s);
            plan.displayCommand = formatCommand(s);
            plan.workingDir = s.cwd;
            return plan;
        }
    }

    // 3. Profili specifici di progetto vs prova singola (spec §3)
    const QString target = req.selectedTarget;
    const bool hasProject = !req.projectDir.isEmpty() && !isScratch;

    if ((prof->id == QLatin1String("c") || prof->id == QLatin1String("cpp")) &&
        hasProject && target.startsWith(QLatin1String("CMake: "))) {
        const QString tgt = target.mid(7).trimmed();
        const QString buildDir = cmakeBuildDirForProject(req.projectDir);
        const QString cmake = QStandardPaths::findExecutable(QStringLiteral("cmake"));
        if (cmake.isEmpty()) {
            plan.error = tr("Manca cmake nel sistema.");
            return plan;
        }
        writeCMakeFileApiQuery(buildDir);
        QString binPath;
        for (const auto &t : parseCMakeFileApiTargets(buildDir)) {
            if (t.name == tgt && !t.artifactAbsPath.isEmpty()) {
                binPath = t.artifactAbsPath;
                break;
            }
        }
        if (binPath.isEmpty())
            binPath = QDir(buildDir).filePath(tgt);
        plan.binaryToClean = binPath;
        plan.cmakeBuildDir = buildDir;
        plan.cmakeTargetName = tgt;
        plan.steps.push_back({cmake, {QStringLiteral("-S"), req.projectDir, QStringLiteral("-B"), buildDir}, req.projectDir});
        plan.steps.push_back({cmake, {QStringLiteral("--build"), buildDir, QStringLiteral("--target"), tgt}, req.projectDir});
        plan.steps.push_back({binPath, {}, req.projectDir});
        plan.workingDir = req.projectDir;
    } else if (prof->id == QLatin1String("rust") && hasProject &&
               QFileInfo::exists(QDir(req.projectDir).filePath(QStringLiteral("Cargo.toml"))) &&
               !target.startsWith(QLatin1String("File corrente"))) {
        const QString cargo = reg.resolveExecutable(QStringLiteral("rust"), QStringLiteral("compiler"), QStringLiteral("cargo"));
        if (cargo.isEmpty()) {
            plan.error = tr("Manca cargo nel sistema. Configura il percorso o usa rustc su file singolo.");
            return plan;
        }
        QStringList args{QStringLiteral("run")};
        if (target.startsWith(QLatin1String("Cargo --bin ")))
            args << QStringLiteral("--bin") << target.mid(12).trimmed();
        plan.steps.push_back({cargo, args, req.projectDir});
        plan.workingDir = req.projectDir;
    } else if (prof->id == QLatin1String("go") && hasProject &&
               QFileInfo::exists(QDir(req.projectDir).filePath(QStringLiteral("go.mod"))) &&
               target != QLatin1String("File corrente")) {
        const QString go = reg.resolveExecutable(QStringLiteral("go"), QStringLiteral("compiler"), QStringLiteral("go"));
        if (go.isEmpty()) {
            plan.error = tr("Manca go nel sistema.");
            return plan;
        }
        plan.steps.push_back({go, {QStringLiteral("run"), QStringLiteral(".")}, effectiveDir});
        plan.workingDir = effectiveDir;
    } else if (prof->id == QLatin1String("python")) {
        const QString py = detectPythonInterpreter(req.projectDir, prof->id);
        const bool pyFound =
            !py.isEmpty() && ((QFileInfo::exists(py) && QFileInfo(py).isExecutable()) ||
                              !QStandardPaths::findExecutable(py).isEmpty());
        if (!pyFound) {
            plan.error =
                tr("Manca %1 nel sistema. Usa Configura nella tendina del linguaggio per scegliere un eseguibile.")
                    .arg(py.isEmpty() ? QStringLiteral("python3") : py);
            return plan;
        }
        QString entry = effectiveFile;
        if (hasProject && target.startsWith(QLatin1String("Punto d'ingresso: ")))
            entry = QDir(req.projectDir).filePath(target.mid(18).trimmed());
        plan.steps.push_back({py, {entry}, hasProject ? req.projectDir : effectiveDir});
        plan.workingDir = hasProject ? req.projectDir : effectiveDir;
    } else if (!prof->runSteps.isEmpty()) {
        // Profilo generico / prova singola (C, C++, Rust, Go, Ruby, Bash, JSON personalizzati)
        for (int i = 0; i < prof->runSteps.size(); ++i) {
            RunStepSpec s;
            QString prog = LanguageRegistry::substituteVar(prof->runSteps[i].program, vars);
            if (i == 0 && !prog.startsWith('/')) {
                const QString resolved = reg.resolveExecutable(prof->id, QStringLiteral("compiler"), prog);
                if (resolved.isEmpty()) {
                    plan.error = tr("Manca %1 nel sistema. Usa Configura nella tendina del linguaggio per scegliere un eseguibile.")
                                     .arg(prog);
                    return plan;
                }
                prog = resolved;
            }
            s.program = prog;
            s.args = LanguageRegistry::substituteArgs(prof->runSteps[i].args, vars);
            s.cwd = LanguageRegistry::substituteVar(prof->runSteps[i].cwd.isEmpty() ? QStringLiteral("{fileDir}") : prof->runSteps[i].cwd, vars);
            plan.steps.push_back(s);
            if (prof->runSteps[i].program == QLatin1String("{outBinary}"))
                plan.binaryToClean = outBinary;
        }
    } else {
        plan.error = tr("Nessun comando di esecuzione configurato per %1.").arg(prof->label);
        return plan;
    }

    QStringList disp;
    for (const RunStepSpec &s : plan.steps)
        disp << formatCommand(s);
    plan.displayCommand = disp.join(QStringLiteral(" && "));
    return plan;
}

void RunController::run(const RunRequest &req)
{
    if (!m_panel || !m_term)
        return;
    if (m_running)
        stop();

    m_plan = buildPlan(req);
    if (!m_plan.error.isEmpty()) {
        m_panel->showView(BottomPanel::View::Run);
        m_term->clearOutput();
        m_term->appendSystemMessage(m_plan.error, true);
        m_panel->setRunState(false, m_plan.displayCommand, tr("Errore"));
        emit runError(m_plan.error);
        return;
    }

    // Rimuove il vecchio binario prima di compilare: se la compilazione fallisce non si avvia mai! (spec §3)
    if (!m_plan.binaryToClean.isEmpty())
        QFile::remove(m_plan.binaryToClean);

    m_lastCommand = m_plan.displayCommand;
    m_stoppedByUser = false;
    m_running = true;
    m_stepIndex = 0;

    m_panel->showView(BottomPanel::View::Run);
    m_term->clearOutput();
    m_term->setBaseWorkingDir(m_plan.workingDir);
    m_term->appendSystemMessage(QStringLiteral("$ ") + m_plan.displayCommand, false);
    m_panel->setRunState(true, m_plan.displayCommand, tr("In esecuzione…"));

    emit runStarted(m_plan.displayCommand);
    startStep(0);
}

void RunController::startStep(int index)
{
    if (index < 0 || index >= m_plan.steps.size()) {
        m_running = false;
        m_panel->setRunState(false, m_lastCommand, tr("Completato (0)"));
        emit runFinished(0, false);
        return;
    }
    m_stepIndex = index;
    RunStepSpec s = m_plan.steps.at(index);
    // Se è l'ultimo passo di un bersaglio CMake, risolve il percorso ESATTO dell'artefatto dalla File API!
    if (index == m_plan.steps.size() - 1 && !m_plan.cmakeBuildDir.isEmpty() && !m_plan.cmakeTargetName.isEmpty()) {
        for (const auto &t : parseCMakeFileApiTargets(m_plan.cmakeBuildDir)) {
            if (t.name == m_plan.cmakeTargetName && !t.artifactAbsPath.isEmpty()) {
                s.program = t.artifactAbsPath;
                break;
            }
        }
    }
    if (!m_term->startProcess(s.program, s.args, s.cwd)) {
        m_running = false;
        m_lastExitCode = 127;
        m_panel->setRunState(false, m_lastCommand, tr("Avvio non riuscito"));
        emit runFinished(127, false);
    }
}

void RunController::onStepFinished(int exitCode, bool crashed)
{
    if (!m_running)
        return;
    m_lastExitCode = exitCode;

    if (m_stoppedByUser) {
        m_running = false;
        m_term->appendSystemMessage(tr("[Interrotto dall'utente]"), false);
        m_panel->setRunState(false, m_lastCommand, tr("Interrotto"));
        emit runFinished(exitCode, true);
        return;
    }

    // Se un passo (es. compilazione) fallisce, NON proseguire ai passi successivi! (spec §3)
    if (exitCode != 0 || crashed) {
        m_running = false;
        const bool wasBuildStep = (m_stepIndex + 1 < m_plan.steps.size());
        m_term->appendSystemMessage(
            wasBuildStep ? tr("[Compilazione non riuscita (codice %1): esecuzione annullata]").arg(exitCode)
                         : tr("[Processo terminato con codice %1]").arg(exitCode),
            true);
        m_panel->setRunState(false, m_lastCommand, tr("Errore (%1)").arg(exitCode));
        emit runFinished(exitCode, false);
        return;
    }

    if (m_stepIndex + 1 < m_plan.steps.size()) {
        startStep(m_stepIndex + 1);
    } else {
        m_running = false;
        m_term->appendSystemMessage(tr("[Terminato con codice 0]"), false);
        m_panel->setRunState(false, m_lastCommand, tr("Uscita 0"));
        emit runFinished(0, false);
    }
}

void RunController::stop()
{
    if (!m_running)
        return;
    m_stoppedByUser = true;
    m_term->stopProcess();
}
