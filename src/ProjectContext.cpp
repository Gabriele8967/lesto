#include "ProjectContext.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QSettings>

#include <atomic>

namespace {
std::atomic<ProjectId> s_nextProjectId{1};
QMutex s_rootIdMutex;
QHash<QString, ProjectId> s_stableRootIds;
}

ProjectContext::ProjectContext(QObject *parent) : QObject(parent)
{
    m_current = scratchIdentity();
}

ProjectId ProjectContext::nextProjectId()
{
    return s_nextProjectId.fetch_add(1, std::memory_order_relaxed);
}

static ProjectId stableIdForCanonicalRoot(const QString &canonicalRoot)
{
    if (canonicalRoot.isEmpty())
        return 0;
    QMutexLocker lk(&s_rootIdMutex);
    auto it = s_stableRootIds.constFind(canonicalRoot);
    if (it != s_stableRootIds.constEnd())
        return it.value();
    const ProjectId fresh = s_nextProjectId.fetch_add(1, std::memory_order_relaxed);
    s_stableRootIds.insert(canonicalRoot, fresh);
    return fresh;
}

QString ProjectContext::canonicalizeDir(const QString &dirPath)
{
    if (dirPath.trimmed().isEmpty())
        return {};
    const QFileInfo fi(dirPath);
    const QString canon = fi.canonicalFilePath();
    if (!canon.isEmpty())
        return QDir::cleanPath(canon);
    return QDir::cleanPath(QDir(dirPath).absolutePath());
}

bool ProjectContext::isPathInsideDir(const QString &filePath, const QString &canonicalDir)
{
    if (filePath.isEmpty() || canonicalDir.isEmpty())
        return false;
    const QFileInfo fi(filePath);
    const QString canonFile = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
    const QString cleanDir = QDir::cleanPath(canonicalDir);
    return canonFile == cleanDir || canonFile.startsWith(cleanDir + QLatin1Char('/'));
}

ProjectIdentity ProjectContext::scratchIdentity()
{
    ProjectIdentity id;
    id.id = 0;
    id.canonicalRoot.clear();
    id.trust = TrustState::Untrusted;
    return id;
}

ProjectIdentity ProjectContext::sampleIdentity()
{
    ProjectIdentity id;
    id.id = 0;
    id.canonicalRoot.clear();
    id.trust = TrustState::BuiltinSample;
    return id;
}

QString ProjectContext::trustKeyV2(const QString &canonicalRoot)
{
    const QByteArray h = QCryptographicHash::hash(canonicalRoot.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("trusted/v2/") + QString::fromLatin1(h);
}

QString ProjectContext::trustKeyLegacy(const QString &absRoot)
{
    return QStringLiteral("trusted/") + QString::fromUtf8(absRoot.toUtf8().toBase64());
}

bool ProjectContext::isDirPersistedTrusted(const QString &dirPath)
{
    const QString canon = canonicalizeDir(dirPath);
    if (canon.isEmpty())
        return false;
    QSettings s;
    if (s.value(trustKeyV2(canon), false).toBool())
        return true;
    if (s.value(trustKeyLegacy(canon), false).toBool())
        return true;
    const QString abs = QDir::cleanPath(QDir(dirPath).absolutePath());
    if (abs != canon && s.value(trustKeyLegacy(abs), false).toBool())
        return true;
    return false;
}

void ProjectContext::persistDirTrust(const QString &dirPath, bool trusted)
{
    const QString canon = canonicalizeDir(dirPath);
    if (canon.isEmpty())
        return;
    QSettings s;
    if (trusted) {
        s.setValue(trustKeyV2(canon), true);
        s.setValue(trustKeyLegacy(canon), true);
    } else {
        s.remove(trustKeyV2(canon));
        s.remove(trustKeyLegacy(canon));
    }
}

ProjectIdentity ProjectContext::openProject(const QString &dirPath, bool explicitTrust)
{
    const QString canon = canonicalizeDir(dirPath);
    if (canon.isEmpty()) {
        closeProject();
        return m_current;
    }

    const bool persisted = isDirPersistedTrusted(canon);
    if (explicitTrust && !persisted)
        persistDirTrust(canon, true);

    // #25: usa un ProjectId stabile per canonicalRoot così tornare B -> A mantiene
    // l'appartenenza delle eventuali schede sporche trattenute di A!
    m_current.id = stableIdForCanonicalRoot(canon);
    m_current.canonicalRoot = canon;
    m_current.trust = (explicitTrust || persisted) ? TrustState::Trusted : TrustState::Untrusted;
    emit projectChanged(m_current);
    emit trustChanged(m_current);
    return m_current;
}

void ProjectContext::closeProject()
{
    if (m_current.isScratch())
        return;
    m_current = scratchIdentity();
    emit projectChanged(m_current);
    emit trustChanged(m_current);
}

void ProjectContext::grantTrust(bool persist)
{
    // Non promuove MAI Scratch! Solo un progetto reale ha una radice da abilitare.
    if (m_current.isScratch() || m_current.canonicalRoot.isEmpty())
        return;
    m_current.trust = TrustState::Trusted;
    if (persist)
        persistDirTrust(m_current.canonicalRoot, true);
    emit trustChanged(m_current);
}
