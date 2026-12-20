#include "SessionManager.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

namespace {

QString projectKey(const QString &projectDir)
{
    const QString norm = projectDir.isEmpty() ? QStringLiteral("__global__") : QDir(projectDir).absolutePath();
    return QString::fromLatin1(QCryptographicHash::hash(norm.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
}

QString sessionsDir()
{
    const QString d = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/lesto/sessions");
    QDir().mkpath(d);
    return d;
}

} // namespace

QStringList SessionManager::recentProjects()
{
    QSettings s;
    QStringList list = s.value(QStringLiteral("projects/recent")).toStringList();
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

QString SessionManager::recoveryDir()
{
    const QString d = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/lesto/recovery");
    QDir().mkpath(d);
    return d;
}

void SessionManager::saveDraft(const RecoveredDraft &draft)
{
    if (draft.draftId.isEmpty())
        return;
    const QString base = recoveryDir() + '/' + draft.draftId;

    QJsonObject meta;
    meta.insert(QStringLiteral("draftId"), draft.draftId);
    meta.insert(QStringLiteral("filePath"), draft.filePath);
    meta.insert(QStringLiteral("languageId"), draft.languageId);
    meta.insert(QStringLiteral("cursorLine"), draft.cursorLine);
    meta.insert(QStringLiteral("cursorCol"), draft.cursorCol);

    QSaveFile mf(base + QStringLiteral(".meta.json"));
    if (mf.open(QIODevice::WriteOnly)) {
        mf.write(QJsonDocument(meta).toJson(QJsonDocument::Compact));
        mf.commit();
    }
    QSaveFile cf(base + QStringLiteral(".content"));
    if (cf.open(QIODevice::WriteOnly)) {
        cf.write(draft.content);
        cf.commit();
    }
}

void SessionManager::removeDraft(const QString &draftId)
{
    if (draftId.isEmpty())
        return;
    const QString base = recoveryDir() + '/' + draftId;
    QFile::remove(base + QStringLiteral(".meta.json"));
    QFile::remove(base + QStringLiteral(".content"));
}

QVector<RecoveredDraft> SessionManager::loadAllDrafts()
{
    QVector<RecoveredDraft> out;
    QDir dir(recoveryDir());
    const QFileInfoList metas = dir.entryInfoList({QStringLiteral("*.meta.json")}, QDir::Files, QDir::Time);
    for (const QFileInfo &fi : metas) {
        QFile mf(fi.absoluteFilePath());
        if (!mf.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject meta = QJsonDocument::fromJson(mf.readAll()).object();
        const QString id = meta.value(QStringLiteral("draftId")).toString();
        if (id.isEmpty())
            continue;
        QFile cf(dir.filePath(id + QStringLiteral(".content")));
        if (!cf.open(QIODevice::ReadOnly))
            continue;
        RecoveredDraft d;
        d.draftId = id;
        d.filePath = meta.value(QStringLiteral("filePath")).toString();
        d.languageId = meta.value(QStringLiteral("languageId")).toString();
        d.cursorLine = meta.value(QStringLiteral("cursorLine")).toInt(0);
        d.cursorCol = meta.value(QStringLiteral("cursorCol")).toInt(0);
        d.content = cf.readAll();
        out.push_back(d);
    }
    return out;
}

void SessionManager::clearAllDrafts()
{
    QDir dir(recoveryDir());
    for (const QFileInfo &fi : dir.entryInfoList(QDir::Files))
        QFile::remove(fi.absoluteFilePath());
}

void SessionManager::markSessionRunning(bool running)
{
    QSettings s;
    s.setValue(QStringLiteral("session/running"), running);
    s.sync();
}

bool SessionManager::hadUncleanShutdown()
{
    QSettings s;
    return s.value(QStringLiteral("session/running"), false).toBool();
}
