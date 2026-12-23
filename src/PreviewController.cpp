#include "PreviewController.h"

#include "Clock.h"
#include "LatexContext.h"
#include "ProjectMirror.h"
#include "TimingLog.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDate>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace {

QByteArray computeFileSha256Hex(const QString &absPath)
{
    QFile f(absPath);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    while (!f.atEnd())
        h.addData(f.read(65536));
    return h.result().toHex();
}

bool writeFileIfDifferent(const QString &absPath, const QByteArray &data)
{
    QFile ex(absPath);
    if (ex.open(QIODevice::ReadOnly) && ex.size() == data.size() && ex.readAll() == data)
        return true;
    ex.close();
    QDir().mkpath(QFileInfo(absPath).absolutePath());
    QFile out(absPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return out.write(data) == data.size();
}

// Impronta deterministica di TUTTI i file presenti nel mirror del progetto (escluso il .tex principale):
// invalida automaticamente il formato precompilato se compare o sparisce un qualsiasi file locale
// (es. nuovo .sty/.cls/.cfg che fa shadowing di un pacchetto di sistema, o file per \InputIfFileExists).
QString computeProjectShadowFingerprint(const QString &mirrorSrcDir, const QString &mainRelPath)
{
    const QDir root(mirrorSrcDir);
    const QString normMain = QDir::cleanPath(mainRelPath);
    QStringList relFiles;
    QDirIterator it(mirrorSrcDir, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString abs = it.next();
        const QString rel = QDir::cleanPath(root.relativeFilePath(abs));
        if (rel == normMain)
            continue;
        relFiles.push_back(rel);
    }
    std::sort(relFiles.begin(), relFiles.end());
    QCryptographicHash h(QCryptographicHash::Sha256);
    for (const QString &rel : relFiles) {
        h.addData(rel.toUtf8());
        h.addData(QByteArrayView("\0", 1));
    }
    return QString::fromLatin1(h.result().toHex());
}

QString resolveFlsPath(const QString &pwd, const QString &rawPath)
{
    const QString joined = QFileInfo(rawPath).isAbsolute() ? rawPath : QDir(pwd).filePath(rawPath);
    const QFileInfo fi(joined);
    const QString canon = fi.canonicalFilePath();
    return canon.isEmpty() ? QDir::cleanPath(fi.absoluteFilePath()) : canon;
}

// Si compila dalla cartella del documento principale; i file indicati a partire dalla radice del progetto
// (per esempio \input{capitoli/uno} con il documento in tesi/) si trovano lo stesso.
QProcessEnvironment texEnvironment(const QString &workDir, const QString &mirrorRoot)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (QDir::cleanPath(workDir) == QDir::cleanPath(mirrorRoot))
        return env;
    const QChar sep = QDir::listSeparator();
    for (const char *name : {"TEXINPUTS", "BIBINPUTS", "BSTINPUTS"}) {
        const QString key = QString::fromLatin1(name);
        // Il separatore finale mantiene le cartelle predefinite di TeX.
        env.insert(key, QStringLiteral(".") + sep + mirrorRoot + sep + env.value(key));
    }
    // Quei file compaiono nel log col percorso intero: senza questo TeX lo spezza a 79 caratteri.
    env.insert(QStringLiteral("max_print_line"), QStringLiteral("1000"));
    return env;
}

struct FlsBuildResult {
    bool ok = false;
    bool hardReject = false; // true se ha aperto file di output imprevisti (es. imakeidx, minitoc)
    QJsonObject manifest;
};

FlsBuildResult parseFlsAndBuildManifest(const QString &flsPath,
                                        const QString &mirrorSrcDir,
                                        const QString &mainRelPath,
                                        const QString &preambleHash,
                                        const QString &preTexPath,
                                        const QString &preLogPath,
                                        const QString &preFmtPath,
                                        const QString &pdflatexExe,
                                        const QString &preBuildShadowFp)
{
    FlsBuildResult res;
    QFile f(flsPath);
    if (!f.open(QIODevice::ReadOnly))
        return res;

    const QString canonMirror = QFileInfo(mirrorSrcDir).canonicalFilePath().isEmpty()
                                    ? QDir::cleanPath(QFileInfo(mirrorSrcDir).absoluteFilePath())
                                    : QFileInfo(mirrorSrcDir).canonicalFilePath();
    const QString mirrorPrefix = canonMirror.endsWith('/') ? canonMirror : (canonMirror + '/');
    const QString canonPreTex = resolveFlsPath(canonMirror, preTexPath);
    const QString canonPreLog = resolveFlsPath(canonMirror, preLogPath);
    const QString canonPreFmt = resolveFlsPath(canonMirror, preFmtPath);
    const QString canonFls = resolveFlsPath(canonMirror, flsPath);

    QString pwd = canonMirror;
    QSet<QString> seenInputs;
    QStringList projectInputPaths;
    QStringList systemInputPaths;

    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.startsWith(QLatin1String("PWD "))) {
            pwd = line.mid(4).trimmed();
        } else if (line.startsWith(QLatin1String("OUTPUT "))) {
            const QString outAbs = resolveFlsPath(pwd, line.mid(7).trimmed());
            if (outAbs != canonPreLog && outAbs != canonPreFmt && outAbs != canonFls) {
                // Il preambolo ha aperto un file di output (es. .idx di imakeidx, .mtc di minitoc, .bcf di biblatex):
                // non è sicuro precompilarlo!
                res.hardReject = true;
                return res;
            }
        } else if (line.startsWith(QLatin1String("INPUT "))) {
            const QString inAbs = resolveFlsPath(pwd, line.mid(6).trimmed());
            if (inAbs.isEmpty() || inAbs == canonPreTex || seenInputs.contains(inAbs))
                continue;
            seenInputs.insert(inAbs);
            if (inAbs.startsWith(mirrorPrefix))
                projectInputPaths.push_back(inAbs);
            else
                systemInputPaths.push_back(inAbs);
        }
    }

    if (systemInputPaths.isEmpty())
        return res; // .fls incompleto o invalido

    std::sort(projectInputPaths.begin(), projectInputPaths.end());
    std::sort(systemInputPaths.begin(), systemInputPaths.end());

    QJsonArray projArr;
    const QDir mirrorDir(canonMirror);
    for (const QString &abs : projectInputPaths) {
        const QByteArray sha = computeFileSha256Hex(abs);
        if (sha.isEmpty())
            return res;
        projArr.append(QJsonObject{
            {QStringLiteral("relPath"), QDir::cleanPath(mirrorDir.relativeFilePath(abs))},
            {QStringLiteral("sha256"), QString::fromLatin1(sha)},
        });
    }

    QJsonArray sysArr;
    for (const QString &abs : systemInputPaths) {
        const QFileInfo fi(abs);
        if (!fi.exists())
            return res;
        sysArr.append(QJsonObject{
            {QStringLiteral("path"), abs},
            {QStringLiteral("size"), fi.size()},
            {QStringLiteral("mtimeMs"), fi.lastModified().toMSecsSinceEpoch()},
        });
    }

    const QFileInfo pdfFi(pdflatexExe);
    if (!pdfFi.exists())
        return res;

    // Se i file del progetto sono cambiati durante -ini, scarta questo formato senza metterlo in blacklist
    const QString postShadowFp = computeProjectShadowFingerprint(canonMirror, mainRelPath);
    if (!preBuildShadowFp.isEmpty() && postShadowFp != preBuildShadowFp)
        return res;

    res.manifest = QJsonObject{
        {QStringLiteral("version"), 2},
        {QStringLiteral("preambleHash"), preambleHash},
        {QStringLiteral("date"), QDate::currentDate().toString(Qt::ISODate)},
        {QStringLiteral("pdflatexPath"), pdfFi.canonicalFilePath().isEmpty() ? pdflatexExe : pdfFi.canonicalFilePath()},
        {QStringLiteral("pdflatexSize"), pdfFi.size()},
        {QStringLiteral("pdflatexMtimeMs"), pdfFi.lastModified().toMSecsSinceEpoch()},
        {QStringLiteral("projectShadowFingerprint"), postShadowFp},
        {QStringLiteral("projectInputs"), projArr},
        {QStringLiteral("systemInputs"), sysArr},
    };
    res.ok = true;
    return res;
}

bool validatePreambleManifest(const QString &manifestFile,
                              const QString &rawFmtFile,
                              const QString &mirrorSrcDir,
                              const QString &preambleHash,
                              const QString &pdflatexExe,
                              const QString &currentShadowFp)
{
    if (!QFileInfo::exists(rawFmtFile) || !QFileInfo::exists(manifestFile))
        return false;
    QFile mf(manifestFile);
    if (!mf.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(mf.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    const QJsonObject o = doc.object();
    if (o.value(QStringLiteral("version")).toInt() != 2)
        return false;
    if (o.value(QStringLiteral("preambleHash")).toString() != preambleHash)
        return false;
    if (o.value(QStringLiteral("date")).toString() != QDate::currentDate().toString(Qt::ISODate))
        return false;
    if (o.value(QStringLiteral("projectShadowFingerprint")).toString() != currentShadowFp)
        return false;

    const QFileInfo pdfFi(pdflatexExe);
    const QString canonPdf = pdfFi.canonicalFilePath().isEmpty() ? pdflatexExe : pdfFi.canonicalFilePath();
    if (!pdfFi.exists() ||
        o.value(QStringLiteral("pdflatexPath")).toString() != canonPdf ||
        o.value(QStringLiteral("pdflatexSize")).toInteger(-1) != pdfFi.size() ||
        o.value(QStringLiteral("pdflatexMtimeMs")).toInteger(-1) != pdfFi.lastModified().toMSecsSinceEpoch()) {
        return false;
    }

    const QDir mirrorDir(mirrorSrcDir);
    const QJsonArray projArr = o.value(QStringLiteral("projectInputs")).toArray();
    for (const QJsonValue &v : projArr) {
        const QJsonObject item = v.toObject();
        const QString rel = item.value(QStringLiteral("relPath")).toString();
        const QByteArray expectedSha = item.value(QStringLiteral("sha256")).toString().toLatin1();
        if (rel.isEmpty() || expectedSha.isEmpty())
            return false;
        const QString abs = mirrorDir.filePath(rel);
        if (!QFileInfo::exists(abs) || computeFileSha256Hex(abs) != expectedSha)
            return false;
    }

    const QJsonArray sysArr = o.value(QStringLiteral("systemInputs")).toArray();
    if (sysArr.isEmpty())
        return false;
    for (const QJsonValue &v : sysArr) {
        const QJsonObject item = v.toObject();
        const QString abs = item.value(QStringLiteral("path")).toString();
        const QFileInfo fi(abs);
        if (!fi.exists() ||
            fi.size() != item.value(QStringLiteral("size")).toInteger(-1) ||
            fi.lastModified().toMSecsSinceEpoch() != item.value(QStringLiteral("mtimeMs")).toInteger(-1)) {
            return false;
        }
    }

    return true;
}

} // namespace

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
    QString shadowFingerprint;
    int preambleNewlines = 0;
    double phaseStart = 0;
    QString outDir;
    QPointer<QProcess> process;
    QTimer delayTimer;
    QTimer timeout;
};

PreviewController::PreviewController(QObject *parent) : QObject(parent)
{
    m_instanceId = QStringLiteral("pc-%1-%2")
                       .arg(QCoreApplication::applicationPid())
                       .arg(QUuid::createUuid().toString(QUuid::WithoutBraces).left(8));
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
    // Ripulisce la workDir privata di questa istanza (mai quella di altre istanze vive)
    if (!m_instanceId.isEmpty()) {
        const QString instWork = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
                                 QStringLiteral("/lesto/work/") + m_instanceId;
        QDir(instWork).removeRecursively();
    }
}

void PreviewController::setInstanceId(const QString &instanceId)
{
    if (instanceId.trimmed().isEmpty() || instanceId == m_instanceId)
        return;
    m_instanceId = instanceId.trimmed();
    if (!m_projectDir.isEmpty() && !m_mainRel.isEmpty())
        setProject(m_projectDir, m_mainRel);
}

PreviewController::PreambleSplit PreviewController::splitPreamble(const QByteArray &text)
{
    PreambleSplit out;
    int pos = 0;
    int beginDocPos = -1;
    int braceDepth = 0;
    bool inSkipEnv = false;
    QByteArray strippedPreamble;

    while (pos < text.size()) {
        int lineEnd = text.indexOf('\n', pos);
        if (lineEnd < 0)
            lineEnd = text.size();
        // Rimuovi commento % non preceduto da backslash (gestendo \\% correttamente)
        int commentPos = lineEnd;
        for (int i = pos; i < lineEnd; ++i) {
            if (text.at(i) == '%') {
                int bs = 0;
                for (int k = i - 1; k >= pos && text.at(k) == '\\'; --k)
                    ++bs;
                if ((bs % 2) == 0) {
                    commentPos = i;
                    break;
                }
            }
        }
        const QByteArray codePart = text.mid(pos, commentPos - pos);
        if (codePart.contains("\\begin{verbatim}") || codePart.contains("\\begin{comment}") ||
            codePart.contains("\\begin{lstlisting}") || codePart.contains("\\iffalse")) {
            inSkipEnv = true;
        }

        // Cerca \begin{document} SOLO a livello top-level (braceDepth == 0, fuori da verbatim/macro)
        const int idx = codePart.indexOf("\\begin{document}");
        if (idx >= 0 && !inSkipEnv) {
            // Calcola profondità graffe prima di \begin{document} sulla stessa riga
            int localDepth = braceDepth;
            for (int i = 0; i < idx; ++i) {
                const char ch = codePart.at(i);
                if (ch == '\\' && i + 1 < idx) {
                    ++i;
                    continue;
                }
                if (ch == '{')
                    ++localDepth;
                else if (ch == '}')
                    --localDepth;
            }
            const QByteArray prefix = codePart.left(idx);
            const bool insideMacroOrVerb = localDepth != 0 ||
                                           prefix.contains("\\def") || prefix.contains("\\edef") ||
                                           prefix.contains("\\gdef") || prefix.contains("\\xdef") ||
                                           prefix.contains("\\newcommand") || prefix.contains("\\renewcommand") ||
                                           prefix.contains("\\verb") || prefix.contains("\\lstinline");
            if (insideMacroOrVerb)
                return out; // Nel dubbio, usa pdflatex standard!
            beginDocPos = pos + idx;
            strippedPreamble.append(prefix);
            break;
        }

        strippedPreamble.append(codePart);
        strippedPreamble.append('\n');

        // Aggiorna braceDepth sulla riga corrente
        for (int i = 0; i < codePart.size(); ++i) {
            const char ch = codePart.at(i);
            if (ch == '\\' && i + 1 < codePart.size()) {
                ++i;
                continue;
            }
            if (ch == '{')
                ++braceDepth;
            else if (ch == '}')
                --braceDepth;
        }
        pos = (lineEnd < text.size()) ? lineEnd + 1 : text.size();
    }
    if (beginDocPos <= 0 || inSkipEnv)
        return out;

    const QByteArray preamble = text.left(beginDocPos);
    if (!strippedPreamble.contains("\\documentclass"))
        return out;

    // Nel dubbio usa pdflatex standard: escludi costrutti o pacchetti che dipendono da \jobname,
    // aprono stream di scrittura nel preambolo o contengono \begin{document}/\input/\include/\dump.
    static const QList<QByteArray> unsafeTokens{
        "\\input", "\\include", "\\dump", "\\end{document}", "\\begin{document}",
        "\\jobname", "\\newwrite", "\\openout", "\\immediate\\write",
        "\\makeindex", "\\printindex", "\\makeglossary", "\\makenomenclature",
        "\\verb", "\\begin{verbatim}", "\\begin{comment}", "\\iffalse",
        "imakeidx", "minitoc", "biblatex", "makeidx", "multind", "splitidx"
    };
    for (const QByteArray &tok : unsafeTokens) {
        if (strippedPreamble.contains(tok))
            return out;
    }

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

QString PreviewController::manifestPath(const QString &hash) const
{
    return m_cacheDir + QStringLiteral("/fmt/pre-") + hash + QStringLiteral(".manifest.json");
}

void PreviewController::schedulePreambleFormatBuild(const QString &hash, const QByteArray &preamble)
{
    if (!m_precompiledPreambleEnabled || m_cacheDir.isEmpty() || hash.isEmpty())
        return;
    if (m_failedPreambleHashes.contains(hash) || m_buildingPreambleHashes.contains(hash))
        return;
    if (QFileInfo::exists(rawFmtPath(hash)) && QFileInfo::exists(manifestPath(hash)))
        return;
    if (m_fmtBuildProc && m_fmtBuildProc->state() != QProcess::NotRunning)
        return;

    const QString pdflatex = QStandardPaths::findExecutable(QStringLiteral("pdflatex"));
    if (pdflatex.isEmpty())
        return;

    const QString fmtDir = m_cacheDir + QStringLiteral("/fmt");
    const QString mirrorSrc = m_cacheDir + QStringLiteral("/src");
    const QString compileWorkDir = QFileInfo(QDir(mirrorSrc).filePath(m_mainRel)).absolutePath();
    QDir().mkpath(fmtDir);
    const QString preTex = fmtDir + QStringLiteral("/pre-") + hash + QStringLiteral(".tex");
    {
        QFile f(preTex);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return;
        f.write(preamble);
        f.write("\n\\dump\n");
    }

    const QString preShadowFp = m_active ? m_active->shadowFingerprint : QString();
    const QString mainRel = m_mainRel;
    m_buildingPreambleHashes.insert(hash);
    auto *p = new QProcess(this);
    m_fmtBuildProc = p;
    p->setWorkingDirectory(compileWorkDir);
    p->setProcessEnvironment(texEnvironment(compileWorkDir, mirrorSrc));
    p->setProgram(pdflatex);
    p->setArguments({QStringLiteral("-ini"), QStringLiteral("-recorder"), QStringLiteral("-no-shell-escape"),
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

    connect(p, &QProcess::finished, this,
            [this, p, hash, fmtDir, mirrorSrc, mainRel, preTex, pdflatex, preShadowFp](int code, QProcess::ExitStatus st) {
        p->deleteLater();
        if (m_fmtBuildProc == p)
            m_fmtBuildProc = nullptr;
        const QString gzFmt = fmtDir + QStringLiteral("/pre-") + hash + QStringLiteral(".fmt");
        const QString flsFile = fmtDir + QStringLiteral("/pre-") + hash + QStringLiteral(".fls");
        const QString logFile = fmtDir + QStringLiteral("/pre-") + hash + QStringLiteral(".log");
        const QString rawFmt = rawFmtPath(hash);
        const QString manifestFile = manifestPath(hash);
        if (st != QProcess::NormalExit || code != 0 || !QFileInfo::exists(gzFmt) || !QFileInfo::exists(flsFile)) {
            m_buildingPreambleHashes.remove(hash);
            m_failedPreambleHashes.insert(hash);
            QFile::remove(preTex);
            QFile::remove(gzFmt);
            QFile::remove(flsFile);
            QFile::remove(logFile);
            return;
        }
        struct BuildOutcome {
            bool ok = false;
            bool hardReject = false;
        };
        auto *watcher = new QFutureWatcher<BuildOutcome>(this);
        connect(watcher, &QFutureWatcher<BuildOutcome>::finished, this, [this, watcher, hash] {
            const BuildOutcome bo = watcher->result();
            watcher->deleteLater();
            m_buildingPreambleHashes.remove(hash);
            if (!bo.ok && bo.hardReject)
                m_failedPreambleHashes.insert(hash);
        });
        watcher->setFuture(QtConcurrent::run([fmtDir, mirrorSrc, mainRel, hash, gzFmt, flsFile, logFile,
                                              rawFmt, manifestFile, preTex, pdflatex, preShadowFp]() -> BuildOutcome {
            BuildOutcome bo;
            const FlsBuildResult flsRes = parseFlsAndBuildManifest(
                flsFile, mirrorSrc, mainRel, hash, preTex, logFile, gzFmt, pdflatex, preShadowFp);
            bo.hardReject = flsRes.hardReject;

            const QString uniq = QStringLiteral(".%1.%2.tmp")
                                     .arg(QCoreApplication::applicationPid())
                                     .arg(QUuid::createUuid().toString(QUuid::WithoutBraces).left(8));
            const QString tmpRaw = rawFmt + uniq;
            const QString tmpMan = manifestFile + uniq;
            QFile::remove(tmpRaw);
            QFile::remove(tmpMan);

            bool unpacked = false;
            if (flsRes.ok) {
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
            }

            QFile::remove(gzFmt);
            QFile::remove(preTex);
            QFile::remove(flsFile);
            QFile::remove(logFile);

            if (!flsRes.ok || !unpacked) {
                QFile::remove(tmpRaw);
                return bo;
            }

            // Scrive manifest JSON atomicamente prima di esporre .raw.fmt
            {
                QFile mf(tmpMan);
                if (!mf.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
                    mf.write(QJsonDocument(flsRes.manifest).toJson(QJsonDocument::Indented)) < 0) {
                    QFile::remove(tmpRaw);
                    QFile::remove(tmpMan);
                    return bo;
                }
            }
            QFile::remove(manifestFile);
            QFile::remove(rawFmt);
            if (!QFile::rename(tmpMan, manifestFile) || !QFile::rename(tmpRaw, rawFmt)) {
                QFile::remove(tmpMan);
                QFile::remove(tmpRaw);
                QFile::remove(manifestFile);
                QFile::remove(rawFmt);
                return bo;
            }
            // Conserva al massimo 4 formati precompilati recenti nella cache (con relativo manifest)
            const QFileInfoList old = QDir(fmtDir).entryInfoList({QStringLiteral("pre-*.raw.fmt")}, QDir::Files, QDir::Time);
            for (int i = 4; i < old.size(); ++i) {
                const QString oldFmt = old.at(i).absoluteFilePath();
                QFile::remove(oldFmt);
                QString oldMan = oldFmt;
                oldMan.replace(QStringLiteral(".raw.fmt"), QStringLiteral(".manifest.json"));
                QFile::remove(oldMan);
            }
            bo.ok = true;
            return bo;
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
    if (projectDir.isEmpty() || mainRelPath.isEmpty()) {
        ++m_targetGen;
        m_debounce.stop();
        abortActive();
        m_pendingDraft.reset();
        m_pendingFull.reset();
        m_projectDir.clear();
        m_mainRel.clear();
        m_cacheDir.clear();
        m_mirror.reset();
        m_latestRev = 0;
        m_lastQueuedRev = 0;
        m_newestDelivered = 0;
        emit stateChanged();
        return;
    }

    const QString absProj = QDir(projectDir).absolutePath();
    const QByteArray key = QCryptographicHash::hash(absProj.toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
    // #18: workDir isolata per istanza (`work/<instanceId>/<projHash>`)
    const QString newCacheDir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
                                QStringLiteral("/lesto/work/") + m_instanceId + QLatin1Char('/') +
                                QString::fromLatin1(key);
    const bool targetChanged = (absProj != m_projectDir || mainRelPath != m_mainRel || newCacheDir != m_cacheDir);

    m_projectDir = absProj;
    m_mainRel = mainRelPath;
    m_cacheDir = newCacheDir;
    QDir().mkpath(m_cacheDir);
    m_mirror = std::make_shared<ProjectMirror>(m_projectDir, m_cacheDir + "/src");

    if (targetChanged) {
        // #19: cambio documento/target LaTeX -> nuova generazione e azzeramento revisioni del target precedente!
        ++m_targetGen;
        m_debounce.stop();
        abortActive();
        m_pendingDraft.reset();
        m_pendingFull.reset();
        m_failedPreambleHashes.clear();
        m_buildingPreambleHashes.clear();
        m_latestRev = 0;
        m_lastQueuedRev = 0;
        m_newestDelivered = 0;
        emit stateChanged();
    }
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
    if (m != Mode::Live)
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
    job.targetGen = m_targetGen;
    job.projectDir = m_projectDir;
    job.mainRelPath = m_mainRel;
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

void PreviewController::requestFull(quint64 requestId)
{
    if (!m_source || !m_enabled || m_projectDir.isEmpty())
        return;
    Job job;
    job.kind = CompileResult::Full;
    job.requestId = requestId;
    job.targetGen = m_targetGen;
    job.projectDir = m_projectDir;
    job.mainRelPath = m_mainRel;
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
    if (next->targetGen != 0 && next->targetGen != m_targetGen) {
        startNext();
        return;
    }

    m_active = std::make_unique<Active>();
    Active &a = *m_active;
    a.job = std::move(*next);
    a.serial = ++m_jobSerial;
    a.phase = Active::Sync;
    a.result.kind = a.job.kind;
    a.result.requestId = a.job.requestId;
    a.result.targetGen = a.job.targetGen;
    a.result.projectDir = a.job.projectDir;
    a.result.mainRelPath = a.job.mainRelPath;
    a.result.rev = a.job.rev;
    a.result.editedAt = a.job.editedAt;
    a.result.requestedAt = a.job.requestedAt;
    a.result.startedAt = Clock::nowMs();
    a.result.engine = engine(a.job.text);
    a.outDir = m_cacheDir + (a.job.kind == CompileResult::Full ? "/out-full" : "/out-draft");
    a.phaseStart = a.result.startedAt;
    ++m_startedJobs;

    // 1) Copia privata + convalida manifest dipendenze (-recorder .fls), nel lavoratore.
    auto mirror = m_mirror;
    QHash<QString, QByteArray> overlays = a.job.overlays.isEmpty()
                                              ? QHash<QString, QByteArray>{{m_mainRel, a.job.text}}
                                              : a.job.overlays;
    overlays.insert(m_mainRel, a.job.text);

    bool eligibleForFmt = false;
    PreambleSplit sp;
    QString rawFmt, manifestFile, pdflatexExe;
    if (a.job.kind == CompileResult::Draft && a.result.engine == QLatin1String("pdflatex") &&
        m_precompiledPreambleEnabled && !a.job.forceNoPrecompiledFmt) {
        sp = splitPreamble(a.job.text);
        if (sp.valid && !m_failedPreambleHashes.contains(sp.hash)) {
            a.preambleHash = sp.hash;
            a.preambleBytes = sp.preamble;
            a.preambleNewlines = sp.preambleNewlines;
            rawFmt = rawFmtPath(sp.hash);
            manifestFile = manifestPath(sp.hash);
            pdflatexExe = QStandardPaths::findExecutable(QStringLiteral("pdflatex"));
            eligibleForFmt = !pdflatexExe.isEmpty();
        }
    }

    struct SyncOut {
        ProjectMirror::Stats stats;
        bool usePrecompiledFmt = false;
        QString shadowFingerprint;
    };

    const QString outDir = a.outDir;
    const QString mirrorSrc = m_cacheDir + QStringLiteral("/src");
    const QString mainRel = m_mainRel;
    const QByteArray fullMainBytes = a.job.text;
    const QByteArray bodyMainBytes = sp.body;
    const QString preambleHash = sp.hash;
    auto *watcher = new QFutureWatcher<SyncOut>(this);
    const quint64 serial = a.serial;
    connect(watcher, &QFutureWatcher<SyncOut>::finished, this, [this, watcher, serial] {
        watcher->deleteLater();
        if (!m_active || m_active->serial != serial)
            return;
        Active &a = *m_active;
        const SyncOut so = watcher->result();
        const ProjectMirror::Stats &st = so.stats;
        a.result.syncMs = Clock::nowMs() - a.phaseStart;
        a.shadowFingerprint = so.shadowFingerprint;
        if (so.usePrecompiledFmt) {
            a.usedPrecompiledFmt = true;
            a.result.usedPrecompiledFmt = true;
            a.fmtPathNoExt = m_cacheDir + QStringLiteral("/fmt/pre-") + a.preambleHash + QStringLiteral(".raw");
        }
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
    watcher->setFuture(QtConcurrent::run(&m_pool, [mirror, overlays, outDir, mirrorSrc, mainRel,
                                                   fullMainBytes, bodyMainBytes, eligibleForFmt,
                                                   rawFmt, manifestFile, preambleHash, pdflatexExe]() -> SyncOut {
        SyncOut out;
        out.stats = mirror->sync(overlays, QFileInfo(mainRel).path());
        QDir().mkpath(outDir);
        // \include scrive <cartella>/<file>.aux: servono le sottocartelle viste dal documento principale.
        const QString mainDir = QFileInfo(mainRel).path();
        const QString prefix = mainDir == QLatin1String(".") ? QString() : mainDir + '/';
        for (const QString &d : mirror->directories()) {
            QDir().mkpath(outDir + '/' + d);
            if (!prefix.isEmpty() && d.startsWith(prefix))
                QDir().mkpath(outDir + '/' + d.mid(prefix.size()));
        }

        // Convalida manifest -recorder DOPO la sincronizzazione del mirror (include disk + schede non salvate!).
        if (eligibleForFmt) {
            out.shadowFingerprint = computeProjectShadowFingerprint(mirrorSrc, mainRel);
            if (validatePreambleManifest(manifestFile, rawFmt, mirrorSrc, preambleHash, pdflatexExe,
                                         out.shadowFingerprint)) {
                out.usePrecompiledFmt = true;
            } else {
                // Formato assente o obsoleto: rimuovi la vecchia copia e compila con pdflatex standard!
                QFile::remove(rawFmt);
                QFile::remove(manifestFile);
            }
        }
        // Scrive esplicitamente il contenuto scelto nel mirror (body se -fmt valido, sorgente completo altrimenti)
        // così non può mai restare un body senza preambolo da una compilazione precedente!
        writeFileIfDifferent(QDir(mirrorSrc).filePath(mainRel),
                             out.usePrecompiledFmt ? bodyMainBytes : fullMainBytes);
        return out;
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
    // Compila dalla cartella del file .tex principale così i percorsi relativi (immagini, .bib, .cls, \input)
    // funzionano anche quando il documento è in una sottocartella del progetto aperto.
    const QString mirrorSrc = m_cacheDir + QStringLiteral("/src");
    const QFileInfo mainFi(QDir(mirrorSrc).filePath(m_mainRel));
    const QString compileWorkDir = mainFi.absolutePath();
    const QString mainBaseFile = mainFi.fileName();
    // #22: prefissa `./` al nome file così file inizianti con `-` (es. `-appunti.tex` o `-pdflatex=...`)
    // non vengono mai interpretati come opzioni da latexmk o pdflatex!
    const QString safeMainRel =
        mainBaseFile.isEmpty() ? mainBaseFile : QStringLiteral("./") + mainBaseFile;
    QStringList args;
    // Nessuno shell escape e nessun file di configurazione del progetto.
    const QStringList common{"-interaction=nonstopmode", "-halt-on-error", "-file-line-error", "-synctex=1"};
    if (a.job.kind == CompileResult::Full) {
        const QString flag = engine == "xelatex" ? "-pdfxe" : engine == "lualatex" ? "-pdflua" : "-pdf";
        args << "-norc" << flag << QStringLiteral("-%1=%1 -no-shell-escape %O %S").arg(engine) << common
             << "-outdir=" + a.outDir << safeMainRel;
    } else {
        args << "-no-shell-escape";
        if (a.usedPrecompiledFmt && !a.fmtPathNoExt.isEmpty())
            args << "-fmt" << a.fmtPathNoExt;
        args << common << "-output-directory=" + a.outDir << safeMainRel;
    }
    a.result.command = exe + ' ' + args.join(' ');

    auto *p = new QProcess(this);
    a.process = p;
    p->setWorkingDirectory(compileWorkDir);
    p->setProcessEnvironment(texEnvironment(compileWorkDir, mirrorSrc));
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
            QFile::remove(manifestPath(badHash));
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
    if (r.targetGen != 0 && r.targetGen != m_targetGen) {
        ++m_discarded;
        TimingLog::instance().record("discarded_target", f);
        return false;
    }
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
