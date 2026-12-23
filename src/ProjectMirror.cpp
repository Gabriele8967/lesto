#include "ProjectMirror.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>

ProjectMirror::ProjectMirror(QString projectDir, QString workDir)
    : m_projectDir(QDir(projectDir).absolutePath()), m_workDir(QDir(workDir).absolutePath())
{
}

bool ProjectMirror::isExcludedName(const QString &name, bool isDir)
{
    static const QSet<QString> dirs{".git", ".hg", ".svn", "node_modules", ".venv", "venv", "target",
                                    "build", "__pycache__", ".cache", "_minted", ".lesto"};
    static const QSet<QString> exts{"aux", "log", "fls", "fdb_latexmk", "synctex", "gz", "out", "toc",
                                    "lof", "lot", "bbl", "blg", "bcf", "run.xml", "nav", "snm", "xdv",
                                    "o", "so", "a", "exe", "pyc", "swp", "tmp"};
    if (isDir)
        return dirs.contains(name) || name.startsWith('.');
    if (name.startsWith(".#") || name.endsWith('~'))
        return true;
    const QString suffix = QFileInfo(name).suffix().toLower();
    if (name.endsWith(".synctex.gz") || name.endsWith(".run.xml"))
        return true;
    return exts.contains(suffix);
}

static bool writeIfChanged(const QString &path, const QByteArray &data)
{
    QFile existing(path);
    if (existing.open(QIODevice::ReadOnly) && existing.size() == data.size() && existing.readAll() == data)
        return false;
    existing.close();
    QDir().mkpath(QFileInfo(path).absolutePath());
    // File nella cache temporanea del mirror: non serve fsync() di QSaveFile a ogni battuta
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return out.write(data) == data.size();
}

ProjectMirror::Stats ProjectMirror::sync(const QHash<QString, QByteArray> &overlays, const QString &focusRelDir)
{
    Stats st;
    QDir().mkpath(m_workDir);

    // 1) Elenca i file del progetto, con un tetto per evitare di copiare la home intera.
    QHash<QString, QFileInfo> files;
    QStringList dirs;
    qint64 total = 0;
    QStringList pending{m_projectDir};
    while (!pending.isEmpty() && !st.truncated) {
        const QString dir = pending.takeFirst();
        QDirIterator di(dir, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
        while (di.hasNext()) {
            di.next();
            QFileInfo fi = di.fileInfo();
            if (fi.isSymLink() && !fi.exists())
                continue;
            const QString rel = QDir(m_projectDir).relativeFilePath(fi.absoluteFilePath());
            if (fi.isDir()) {
                if (!isExcludedName(fi.fileName(), true)) {
                    pending << fi.absoluteFilePath();
                    dirs << rel;
                }
                continue;
            }
            if (isExcludedName(fi.fileName(), false))
                continue;
            ++st.scanned;
            total += fi.size();
            if (st.scanned > kMaxFiles || total > kMaxBytes) {
                st.truncated = true;
                break;
            }
            files.insert(rel, fi);
        }
    }
    if (st.truncated) {
        // Ripiega sulla sottocartella del documento principale (se diversa dalla radice),
        // altrimenti sui soli file nella radice del progetto.
        files.clear();
        dirs.clear();
        const QString cleanFocus = QDir::cleanPath(focusRelDir);
        const bool hasSubdirFocus = !cleanFocus.isEmpty() && cleanFocus != QLatin1String(".") &&
                                    !cleanFocus.startsWith(QLatin1String(".."));
        const QString focusAbs = hasSubdirFocus ? QDir(m_projectDir).filePath(cleanFocus) : QString();
        bool focusTruncated = false;
        if (hasSubdirFocus && QFileInfo(focusAbs).isDir()) {
            int subScanned = 0;
            qint64 subTotal = 0;
            QStringList subPending{focusAbs};
            dirs << cleanFocus;
            while (!subPending.isEmpty() && !focusTruncated) {
                const QString d = subPending.takeFirst();
                QDirIterator di(d, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
                while (di.hasNext()) {
                    di.next();
                    QFileInfo fi = di.fileInfo();
                    if (fi.isSymLink() && !fi.exists())
                        continue;
                    const QString rel = QDir(m_projectDir).relativeFilePath(fi.absoluteFilePath());
                    if (fi.isDir()) {
                        if (!isExcludedName(fi.fileName(), true)) {
                            subPending << fi.absoluteFilePath();
                            dirs << rel;
                        }
                        continue;
                    }
                    if (isExcludedName(fi.fileName(), false))
                        continue;
                    ++subScanned;
                    subTotal += fi.size();
                    if (subScanned > kMaxFiles || subTotal > kMaxBytes) {
                        focusTruncated = true;
                        break;
                    }
                    files.insert(rel, fi);
                }
            }
            if (focusTruncated) {
                files.clear();
                dirs.clear();
                dirs << cleanFocus;
                QDir fdir(focusAbs);
                for (const QFileInfo &fi : fdir.entryInfoList(QDir::Files)) {
                    if (!isExcludedName(fi.fileName(), false) && fi.size() < 64 * 1024 * 1024)
                        files.insert(QDir(m_projectDir).relativeFilePath(fi.absoluteFilePath()), fi);
                }
            }
        } else {
            QDir top(m_projectDir);
            for (const QFileInfo &fi : top.entryInfoList(QDir::Files)) {
                if (!isExcludedName(fi.fileName(), false) && fi.size() < 64 * 1024 * 1024)
                    files.insert(fi.fileName(), fi);
            }
        }
        st.error = hasSubdirFocus && !focusTruncated
                       ? QStringLiteral("Cartella progetto troppo grande: copiata solo la cartella del documento")
                       : QStringLiteral("Cartella troppo grande: copiati solo i file accanto al documento");
    }
    m_dirs = dirs;

    // 2) Copia i file nuovi o cambiati. Le bozze aperte sostituiscono la versione su disco.
    for (auto i = files.cbegin(); i != files.cend(); ++i) {
        const QString &rel = i.key();
        if (overlays.contains(rel))
            continue;
        const QFileInfo &fi = i.value();
        Entry &known = m_known[rel];
        const QString dst = m_workDir + '/' + rel;
        if (known.size == fi.size() && known.mtime == fi.lastModified() && QFileInfo::exists(dst))
            continue;
        QDir().mkpath(QFileInfo(dst).absolutePath());
        QFile::remove(dst + ".lesto-tmp");
        if (QFile::copy(fi.absoluteFilePath(), dst + ".lesto-tmp")) {
            QFile::remove(dst);
            QFile::rename(dst + ".lesto-tmp", dst);
            ++st.copied;
            st.bytesCopied += fi.size();
            known.size = fi.size();
            known.mtime = fi.lastModified();
        }
    }
    for (auto o = overlays.cbegin(); o != overlays.cend(); ++o) {
        const QString dst = m_workDir + '/' + o.key();
        if (m_overlayHash.value(o.key()) == o.value() && QFileInfo::exists(dst))
            continue;
        if (writeIfChanged(dst, o.value())) {
            ++st.copied;
            st.bytesCopied += o.value().size();
        }
        m_overlayHash.insert(o.key(), o.value());
        m_known.remove(o.key()); // al prossimo giro senza bozza ricopia dal disco
    }

    // 3) Rimuove dalla copia i file spariti dal progetto.
    for (auto k = m_known.begin(); k != m_known.end();) {
        if (!files.contains(k.key()) && !overlays.contains(k.key())) {
            QFile::remove(m_workDir + '/' + k.key());
            ++st.removed;
            k = m_known.erase(k);
        } else {
            ++k;
        }
    }
    return st;
}
