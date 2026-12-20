#include "SessionManager.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

#include <csignal>

namespace {

QString projectKey(const QString &projectDir)
{
    const QString norm = projectDir.isEmpty() ? QStringLiteral("__global__") : QDir(projectDir).absolutePath();
    return QString::fromLatin1(QCryptographicHash::hash(norm.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
}

bool isPidAliveNonZombie(qint64 pid)
{
    if (pid <= 0)
        return false;
    if (::kill(pid_t(pid), 0) != 0)
        return false;
    QFile statFile(QStringLiteral("/proc/%1/stat").arg(pid));
    if (statFile.open(QIODevice::ReadOnly)) {
        const QByteArray d = statFile.readAll();
        const int rp = d.lastIndexOf(')');
        if (rp >= 0 && rp + 2 < d.size()) {
            const char state = d.at(rp + 2);
            if (state == 'Z' || state == 'X')
                return false;
        }
    }
    return true;
}

void copyFileIfMissing(const QString &src, const QString &dst)
{
    if (QFileInfo::exists(dst))
        return;
    QDir().mkpath(QFileInfo(dst).absolutePath());
    QFile in(src);
    if (!in.open(QIODevice::ReadOnly))
        return;
    QSaveFile out(dst);
    if (out.open(QIODevice::WriteOnly)) {
        out.write(in.readAll());
        out.commit();
    }
}

} // namespace

QString SessionManager::stateBaseDir()
{
    const QByteArray xdgState = qgetenv("XDG_STATE_HOME").trimmed();
    QString base;
    if (!xdgState.isEmpty()) {
        base = QString::fromLocal8Bit(xdgState) + QStringLiteral("/lesto");
    } else {
        base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/lesto");
    }
    QDir().mkpath(base);
    return base;
}

QString SessionManager::sessionsDir()
{
    migrateFromLegacyCacheIfNeeded();
    const QString d = stateBaseDir() + QStringLiteral("/sessions");
    QDir().mkpath(d);
    return d;
}

QString SessionManager::recoveryDir()
{
    migrateFromLegacyCacheIfNeeded();
    const QString d = stateBaseDir() + QStringLiteral("/recovery");
    QDir().mkpath(d);
    return d;
}

QString SessionManager::instancesDir()
{
    const QString d = stateBaseDir() + QStringLiteral("/instances");
    QDir().mkpath(d);
    return d;
}

void SessionManager::migrateFromLegacyCacheIfNeeded()
{
    const QString cacheBase =
        QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/lesto");
    const QString newBase = stateBaseDir();
    if (QDir(cacheBase).absolutePath() == QDir(newBase).absolutePath())
        return;

    // Migra sessioni legacy da XDG_CACHE_HOME/lesto/sessions -> stateBaseDir/sessions
    const QString oldSessions = cacheBase + QStringLiteral("/sessions");
    if (QFileInfo::exists(oldSessions)) {
        const QString newSessions = newBase + QStringLiteral("/sessions");
        QDir().mkpath(newSessions);
        for (const QFileInfo &fi : QDir(oldSessions).entryInfoList({QStringLiteral("*.json")}, QDir::Files)) {
            copyFileIfMissing(fi.absoluteFilePath(), QDir(newSessions).filePath(fi.fileName()));
            QFile::remove(fi.absoluteFilePath());
        }
    }

    // Migra bozze legacy da XDG_CACHE_HOME/lesto/recovery -> stateBaseDir/recovery/legacy
    const QString oldRec = cacheBase + QStringLiteral("/recovery");
    if (QFileInfo::exists(oldRec)) {
        const QString legacyDst = newBase + QStringLiteral("/recovery/legacy");
        QDirIterator di(oldRec, QDir::Files, QDirIterator::Subdirectories);
        while (di.hasNext()) {
            const QString src = di.next();
            const QString rel = QDir(oldRec).relativeFilePath(src);
            const QString dst = QDir(legacyDst).filePath(rel);
            copyFileIfMissing(src, dst);
            QFile::remove(src);
        }
    }
}

QStringList SessionManager::recentProjects()
{
    QSettings s;
    const QStringList list = s.value(QStringLiteral("projects/recent")).toStringList();
    QStringList valid;
    for (const QString &p : list) {
        if (QFileInfo::exists(p) && QFileInfo(p).isDir() && !valid.contains(p))
            valid << p;
        if (valid.size() == 3)
            break;
    }
    return valid;
}

void SessionManager::addRecentProject(const QString &dirPath)
{
    if (dirPath.isEmpty())
        return;
    const QString abs = QDir(dirPath).absolutePath();
    QSettings s;
    QStringList list = s.value(QStringLiteral("projects/recent")).toStringList();
    list.removeAll(abs);
    list.prepend(abs);
    while (list.size() > 3)
        list.removeLast();
    s.setValue(QStringLiteral("projects/recent"), list);
}

QString SessionManager::lastProjectDir()
{
    QSettings s;
    return s.value(QStringLiteral("projects/last")).toString();
}

void SessionManager::setLastProjectDir(const QString &dirPath)
{
    QSettings s;
    s.setValue(QStringLiteral("projects/last"), dirPath.isEmpty() ? QString() : QDir(dirPath).absolutePath());
}

void SessionManager::saveProjectSession(const ProjectSessionState &state)
{
    QJsonObject root;
    root.insert(QStringLiteral("projectDir"), state.projectDir);
    root.insert(QStringLiteral("activeTabIndex"), state.activeTabIndex);
    root.insert(QStringLiteral("sidebarVisible"), state.sidebarVisible);
    root.insert(QStringLiteral("viewMode"), state.viewMode);
    root.insert(QStringLiteral("pdfPage"), state.pdfPage);
    root.insert(QStringLiteral("pdfZoom"), state.pdfZoom);
    root.insert(QStringLiteral("pdfFitWidth"), state.pdfFitWidth);
    root.insert(QStringLiteral("runTarget"), state.runTarget);
    root.insert(QStringLiteral("latexMainFile"), state.latexMainFile);

    QJsonArray expanded;
    for (const QString &e : state.expandedFolders)
        expanded.append(e);
    root.insert(QStringLiteral("expandedFolders"), expanded);

    QJsonArray tabs;
    for (const TabSessionState &t : state.tabs) {
        QJsonObject o;
        o.insert(QStringLiteral("filePath"), t.filePath);
        o.insert(QStringLiteral("draftId"), t.draftId);
        o.insert(QStringLiteral("languageId"), t.languageId);
        o.insert(QStringLiteral("cursorLine"), t.cursorLine);
        o.insert(QStringLiteral("cursorCol"), t.cursorCol);
        o.insert(QStringLiteral("isPreview"), t.isPreview);
        tabs.append(o);
    }
    root.insert(QStringLiteral("tabs"), tabs);

    QSaveFile f(sessionsDir() + '/' + projectKey(state.projectDir) + QStringLiteral(".json"));
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

ProjectSessionState SessionManager::loadProjectSession(const QString &projectDir)
{
    ProjectSessionState st;
    st.projectDir = projectDir;
    QFile f(sessionsDir() + '/' + projectKey(projectDir) + QStringLiteral(".json"));
    if (!f.open(QIODevice::ReadOnly))
        return st;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return st;
    const QJsonObject root = doc.object();
    st.activeTabIndex = root.value(QStringLiteral("activeTabIndex")).toInt(0);
    st.sidebarVisible = root.value(QStringLiteral("sidebarVisible")).toBool(true);
    st.viewMode = root.value(QStringLiteral("viewMode")).toInt(0);
    st.pdfPage = root.value(QStringLiteral("pdfPage")).toInt(0);
    st.pdfZoom = root.value(QStringLiteral("pdfZoom")).toDouble(1.0);
    st.pdfFitWidth = root.value(QStringLiteral("pdfFitWidth")).toBool(true);
    st.runTarget = root.value(QStringLiteral("runTarget")).toString();
    st.latexMainFile = root.value(QStringLiteral("latexMainFile")).toString();

    for (const QJsonValue &v : root.value(QStringLiteral("expandedFolders")).toArray())
        st.expandedFolders << v.toString();

    for (const QJsonValue &v : root.value(QStringLiteral("tabs")).toArray()) {
        const QJsonObject o = v.toObject();
        TabSessionState t;
        t.filePath = o.value(QStringLiteral("filePath")).toString();
        t.draftId = o.value(QStringLiteral("draftId")).toString();
        t.languageId = o.value(QStringLiteral("languageId")).toString();
        t.cursorLine = o.value(QStringLiteral("cursorLine")).toInt(0);
        t.cursorCol = o.value(QStringLiteral("cursorCol")).toInt(0);
        t.isPreview = o.value(QStringLiteral("isPreview")).toBool(false);
        st.tabs.push_back(t);
    }
    return st;
}

QString SessionManager::createInstanceId()
{
    const qint64 pid = QCoreApplication::applicationPid();
    const QString uid = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    return QStringLiteral("inst-%1-%2").arg(pid).arg(uid);
}

void SessionManager::registerInstance(const QString &instanceId)
{
    if (instanceId.isEmpty())
        return;
    QSaveFile f(instancesDir() + '/' + instanceId + QStringLiteral(".pid"));
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QByteArray::number(QCoreApplication::applicationPid()));
        f.commit();
    }
}

void SessionManager::unregisterInstance(const QString &instanceId)
{
    if (instanceId.isEmpty())
        return;
    QFile::remove(instancesDir() + '/' + instanceId + QStringLiteral(".pid"));
}

bool SessionManager::isInstanceAlive(const QString &instanceId)
{
    if (instanceId.isEmpty() || instanceId == QLatin1String("legacy"))
        return false;
    QFile f(instancesDir() + '/' + instanceId + QStringLiteral(".pid"));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    bool ok = false;
    const qint64 pid = f.readAll().trimmed().toLongLong(&ok);
    if (!ok || !isPidAliveNonZombie(pid)) {
        // Pulisce file pid stantio di processo morto
        QFile::remove(instancesDir() + '/' + instanceId + QStringLiteral(".pid"));
        return false;
    }
    return true;
}

static quint64 highestDraftGenInDir(const QString &dir, const QString &draftId)
{
    quint64 maxGen = 0;
    const QString prefix = draftId + QStringLiteral(".g");
    const QString suffix = QStringLiteral(".meta.json");
    for (const QFileInfo &fi : QDir(dir).entryInfoList({prefix + QStringLiteral("*") + suffix}, QDir::Files)) {
        const QString name = fi.fileName();
        if (name.startsWith(prefix) && name.endsWith(suffix)) {
            const QString num = name.mid(prefix.size(), name.size() - prefix.size() - suffix.size());
            bool ok = false;
            const quint64 g = num.toULongLong(&ok);
            if (ok && g > maxGen)
                maxGen = g;
        }
    }
    return maxGen;
}

static bool loadDraftFromMeta(const QString &metaPath, const QString &fallbackInst, RecoveredDraft &out)
{
    QFile mf(metaPath);
    if (!mf.open(QIODevice::ReadOnly))
        return false;
    const QJsonDocument doc = QJsonDocument::fromJson(mf.readAll());
    if (!doc.isObject())
        return false;
    const QJsonObject meta = doc.object();
    const QString id = meta.value(QStringLiteral("draftId")).toString();
    if (id.isEmpty())
        return false;

    const QString dirPath = QFileInfo(metaPath).absolutePath();
    const QString contentFileName = meta.value(QStringLiteral("contentFile")).toString();
    const QString contentPath =
        contentFileName.isEmpty() ? (dirPath + '/' + id + QStringLiteral(".content")) : (dirPath + '/' + contentFileName);
    QFile cf(contentPath);
    if (!cf.open(QIODevice::ReadOnly))
        return false;
    const QByteArray raw = cf.readAll();

    // Verifica integrità se presenti size e sha256 (formato generazionale #9)
    if (meta.contains(QStringLiteral("size"))) {
        if (meta.value(QStringLiteral("size")).toVariant().toLongLong() != raw.size())
            return false;
    }
    const QByteArray expectedSha = meta.value(QStringLiteral("sha256")).toString().toLatin1();
    const QByteArray actualSha = QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex();
    if (!expectedSha.isEmpty() && expectedSha != actualSha)
        return false;

    out.instanceId = meta.value(QStringLiteral("instanceId")).toString(fallbackInst);
    out.draftId = id;
    out.projectDir = meta.value(QStringLiteral("projectDir")).toString();
    out.filePath = meta.value(QStringLiteral("filePath")).toString();
    out.languageId = meta.value(QStringLiteral("languageId")).toString();
    out.cursorLine = meta.value(QStringLiteral("cursorLine")).toInt(0);
    out.cursorCol = meta.value(QStringLiteral("cursorCol")).toInt(0);
    out.generation = quint64(meta.value(QStringLiteral("generation")).toVariant().toULongLong());
    out.content = raw;
    out.contentSha256 = actualSha;
    return true;
}

bool SessionManager::saveDraft(const RecoveredDraft &draft)
{
    if (draft.draftId.isEmpty())
        return false;
    const QString inst = draft.instanceId.isEmpty() ? QStringLiteral("legacy") : draft.instanceId;
    const QString dir = recoveryDir() + '/' + inst;
    if (!QDir().mkpath(dir))
        return false;

    const quint64 nextGen = qMax(highestDraftGenInDir(dir, draft.draftId) + 1, draft.generation > 0 ? draft.generation : 1);
    const QString genPrefix = QStringLiteral("%1.g%2").arg(draft.draftId).arg(nextGen);
    const QString contentFileName = genPrefix + QStringLiteral(".content");
    const QString contentPath = dir + '/' + contentFileName;
    const QString metaPath = dir + '/' + genPrefix + QStringLiteral(".meta.json");

    // 1) Scrive prima il contenuto atomicamente e verifica commit
    {
        QSaveFile cf(contentPath);
        if (!cf.open(QIODevice::WriteOnly) || cf.write(draft.content) != draft.content.size() || !cf.commit())
            return false;
    }

    const QByteArray shaHex = QCryptographicHash::hash(draft.content, QCryptographicHash::Sha256).toHex();
    QJsonObject meta;
    meta.insert(QStringLiteral("instanceId"), inst);
    meta.insert(QStringLiteral("draftId"), draft.draftId);
    meta.insert(QStringLiteral("generation"), qint64(nextGen));
    meta.insert(QStringLiteral("contentFile"), contentFileName);
    meta.insert(QStringLiteral("size"), qint64(draft.content.size()));
    meta.insert(QStringLiteral("sha256"), QString::fromLatin1(shaHex));
    meta.insert(QStringLiteral("projectDir"), draft.projectDir);
    meta.insert(QStringLiteral("filePath"), draft.filePath);
    meta.insert(QStringLiteral("languageId"), draft.languageId);
    meta.insert(QStringLiteral("cursorLine"), draft.cursorLine);
    meta.insert(QStringLiteral("cursorCol"), draft.cursorCol);

    // 2) Scrive i metadati atomicamente solo dopo che il contenuto è stato committato
    {
        QSaveFile mf(metaPath);
        const QByteArray metaBytes = QJsonDocument(meta).toJson(QJsonDocument::Compact);
        if (!mf.open(QIODevice::WriteOnly) || mf.write(metaBytes) != metaBytes.size() || !mf.commit()) {
            QFile::remove(contentPath);
            return false;
        }
    }

    // 3) Verifica rileggendo la generazione appena scritta prima di ripulire quelle precedenti
    RecoveredDraft verify;
    if (!loadDraftFromMeta(metaPath, inst, verify) || verify.contentSha256 != shaHex ||
        verify.content.size() != draft.content.size()) {
        return false;
    }

    // 4) Rimuove generazioni precedenti ed eventuali file legacy piatti nella stessa directory
    const QString oldLegacyMeta = dir + '/' + draft.draftId + QStringLiteral(".meta.json");
    const QString oldLegacyContent = dir + '/' + draft.draftId + QStringLiteral(".content");
    QFile::remove(oldLegacyMeta);
    QFile::remove(oldLegacyContent);
    const QString gPrefix = draft.draftId + QStringLiteral(".g");
    for (const QFileInfo &fi : QDir(dir).entryInfoList({gPrefix + QStringLiteral("*")}, QDir::Files)) {
        if (fi.fileName() != contentFileName && fi.fileName() != (genPrefix + QStringLiteral(".meta.json")))
            QFile::remove(fi.absoluteFilePath());
    }
    return true;
}

void SessionManager::removeDraft(const QString &instanceId, const QString &draftId)
{
    if (draftId.isEmpty())
        return;
    const QString inst = instanceId.isEmpty() ? QStringLiteral("legacy") : instanceId;
    const QString dir = recoveryDir() + '/' + inst;
    QFile::remove(dir + '/' + draftId + QStringLiteral(".meta.json"));
    QFile::remove(dir + '/' + draftId + QStringLiteral(".content"));
    for (const QFileInfo &fi : QDir(dir).entryInfoList({draftId + QStringLiteral(".g*")}, QDir::Files))
        QFile::remove(fi.absoluteFilePath());
    // Rimuove la cartella istanza se ora è vuota
    QDir d(dir);
    if (d.exists() && d.entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty())
        d.rmdir(dir);
}

void SessionManager::removeDraft(const QString &draftId)
{
    if (draftId.isEmpty())
        return;
    // Rimuove in eventuali sottocartelle legacy
    const QString root = recoveryDir();
    QFile::remove(root + '/' + draftId + QStringLiteral(".meta.json"));
    QFile::remove(root + '/' + draftId + QStringLiteral(".content"));
    for (const QFileInfo &fi : QDir(root).entryInfoList({draftId + QStringLiteral(".g*")}, QDir::Files))
        QFile::remove(fi.absoluteFilePath());
    removeDraft(QStringLiteral("legacy"), draftId);
}

void SessionManager::clearInstanceDrafts(const QString &instanceId)
{
    if (instanceId.isEmpty())
        return;
    QDir d(recoveryDir() + '/' + instanceId);
    if (d.exists())
        d.removeRecursively();
}

QVector<RecoveredDraft> SessionManager::loadRecoverableDrafts(const QString &currentInstanceId,
                                                              const QString &projectDir,
                                                              const QString &filePathFilter)
{
    QVector<RecoveredDraft> out;
    // Per ogni (instanceId, draftId) conserva SOLO la generazione valida più alta (se crash durante GC)
    QHash<QString, int> bestIndexByKey;
    auto pushDedup = [&](const RecoveredDraft &d) {
        const QString key = d.instanceId + QLatin1Char('/') + d.draftId;
        const auto it = bestIndexByKey.find(key);
        if (it == bestIndexByKey.end()) {
            bestIndexByKey.insert(key, out.size());
            out.push_back(d);
        } else if (d.generation >= out[it.value()].generation) {
            out[it.value()] = d;
        }
    };

    const QString rootPath = recoveryDir();
    const QDir root(rootPath);
    const QString normProj = projectDir.isEmpty() ? QString() : QDir(projectDir).absolutePath();
    const QString normFile = filePathFilter.isEmpty() ? QString() : QFileInfo(filePathFilter).absoluteFilePath();

    auto matches = [&](const RecoveredDraft &d) {
        if (!normFile.isEmpty()) {
            return (!d.filePath.isEmpty() && QFileInfo(d.filePath).absoluteFilePath() == normFile) ||
                   (!normProj.isEmpty() && !d.projectDir.isEmpty() && QDir(d.projectDir).absolutePath() == normProj);
        }
        if (!normProj.isEmpty()) {
            if (!d.projectDir.isEmpty() && QDir(d.projectDir).absolutePath() == normProj)
                return true;
            if (!d.filePath.isEmpty() && QFileInfo(d.filePath).absoluteFilePath().startsWith(normProj + '/'))
                return true;
            return false;
        }
        // Avvio senza argomenti: recupera bozze globali o rimaste orfane
        return true;
    };

    // 1) File piatti legacy nella radice recovery/
    for (const QFileInfo &fi : root.entryInfoList({QStringLiteral("*.meta.json")}, QDir::Files, QDir::Time)) {
        RecoveredDraft d;
        if (loadDraftFromMeta(fi.absoluteFilePath(), QStringLiteral("legacy"), d) && matches(d))
            pushDedup(d);
    }

    // 2) Sottocartelle per istanza recovery/<instId>/ (solo istanze morte o "legacy", mai un'altra istanza viva!)
    for (const QFileInfo &sub : root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString inst = sub.fileName();
        if (inst == currentInstanceId)
            continue;
        if (inst != QLatin1String("legacy") && isInstanceAlive(inst))
            continue; // un'altra istanza Lesto è attiva: non toccare le sue bozze!
        QDir sd(sub.absoluteFilePath());
        for (const QFileInfo &fi : sd.entryInfoList({QStringLiteral("*.meta.json")}, QDir::Files, QDir::Time)) {
            RecoveredDraft d;
            if (loadDraftFromMeta(fi.absoluteFilePath(), inst, d) && matches(d))
                pushDedup(d);
        }
    }
    return out;
}

bool SessionManager::adoptDraft(const RecoveredDraft &oldDraft, const QString &newInstanceId)
{
    if (oldDraft.draftId.isEmpty() || newInstanceId.isEmpty())
        return false;
    RecoveredDraft adopted = oldDraft;
    adopted.instanceId = newInstanceId;
    adopted.generation = 0; // assegna generazione valida nella nuova cartella
    // I7 (#9): scrive e verifica la nuova copia PRIMA di toccare l'originale!
    // Se il salvataggio fallisce, l'originale rimane INTATTO su disco.
    if (!saveDraft(adopted))
        return false;
    if (oldDraft.instanceId != newInstanceId) {
        removeDraft(oldDraft.instanceId, oldDraft.draftId);
        // Rimuove anche eventuale file piatto legacy nella radice
        const QString root = recoveryDir();
        QFile::remove(root + '/' + oldDraft.draftId + QStringLiteral(".meta.json"));
        QFile::remove(root + '/' + oldDraft.draftId + QStringLiteral(".content"));
        for (const QFileInfo &fi : QDir(root).entryInfoList({oldDraft.draftId + QStringLiteral(".g*")}, QDir::Files))
            QFile::remove(fi.absoluteFilePath());
    }
    return true;
}

QVector<RecoveredDraft> SessionManager::loadAllDrafts()
{
    return loadRecoverableDrafts({});
}

void SessionManager::clearAllDrafts()
{
    QDir dir(recoveryDir());
    for (const QFileInfo &fi : dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (fi.isDir())
            QDir(fi.absoluteFilePath()).removeRecursively();
        else
            QFile::remove(fi.absoluteFilePath());
    }
}
