#include "LatexProject.h"

#include "FileExplorer.h"
#include "LatexContext.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

namespace LatexProject {

static QString readTextOrOverlay(const QString &projectDir, const QString &relPath,
                                 const QHash<QString, QByteArray> &overlays)
{
    if (overlays.contains(relPath))
        return QString::fromUtf8(overlays.value(relPath));
    QFile f(QDir(projectDir).filePath(relPath));
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

QString parseMagicRoot(const QString &source)
{
    static const QRegularExpression re(
        QStringLiteral("^\\s*%\\s*!\\s*TEX\\s+root\\s*=\\s*(.+)$"),
        QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    auto m = re.match(source.left(2000));
    return m.hasMatch() ? m.captured(1).trimmed() : QString();
}

bool hasDocumentClass(const QString &source)
{
    static const QRegularExpression re(
        QStringLiteral("^[^%\\n]*\\\\documentclass(?:\\[[^\\]]*\\])?\\{"),
        QRegularExpression::MultilineOption);
    return re.match(source).hasMatch();
}

QStringList parseIncludedFiles(const QString &source)
{
    static const QRegularExpression re(
        QStringLiteral("^[^%\\n]*\\\\(?:input|include|subfile)\\s*\\{([^}]+)\\}"),
        QRegularExpression::MultilineOption);
    QStringList out;
    for (auto it = re.globalMatch(source); it.hasNext();) {
        QString p = it.next().captured(1).trimmed();
        if (p.isEmpty())
            continue;
        if (!p.endsWith(QLatin1String(".tex"), Qt::CaseInsensitive) && !QFileInfo(p).fileName().contains('.'))
            p += QStringLiteral(".tex");
        out << p;
    }
    return out;
}

static void collectIncludedRecursive(const QString &projectDir, const QString &relPath,
                                     const QHash<QString, QByteArray> &overlays,
                                     QSet<QString> &visited, QStringList &ordered)
{
    const QString norm = QDir::cleanPath(relPath);
    if (visited.contains(norm) || visited.size() > 200)
        return;
    const QString abs = QDir(projectDir).filePath(norm);
    if (!overlays.contains(norm) && !QFileInfo::exists(abs))
        return;

    visited.insert(norm);
    ordered << norm;

    const QString src = readTextOrOverlay(projectDir, norm, overlays);
    const QString baseDir = QFileInfo(norm).path();
    for (const QString &inc : parseIncludedFiles(src)) {
        // LaTeX risolve \input/\include rispetto alla root del documento principale,
        // ma proviamo anche relativo al file corrente se non esiste nella root.
        QString cand = QDir::cleanPath(inc);
        if (!overlays.contains(cand) && !QFileInfo::exists(QDir(projectDir).filePath(cand)) &&
            baseDir != QLatin1String(".")) {
            cand = QDir::cleanPath(baseDir + '/' + inc);
        }
        collectIncludedRecursive(projectDir, cand, overlays, visited, ordered);
    }
}

LatexRootResolution resolveMainDocument(const QString &projectDir,
                                        const QString &currentAbsFile,
                                        const QString &rememberedRelRoot)
{
    LatexRootResolution res;
    const QDir proj(projectDir);
    const QString currentRel = QDir::cleanPath(proj.relativeFilePath(QFileInfo(currentAbsFile).absoluteFilePath()));
    res.mainRelPath = currentRel;

    if (projectDir.isEmpty() || currentAbsFile.isEmpty())
        return res;

    // 1) Controlla "% !TEX root = ..." nel file corrente
    QFile curF(currentAbsFile);
    const QString curSrc = curF.open(QIODevice::ReadOnly) ? QString::fromUtf8(curF.readAll()) : QString();
    const QString magic = parseMagicRoot(curSrc);
    if (!magic.isEmpty()) {
        const QString resolved = QFileInfo(QFileInfo(currentAbsFile).absoluteDir().filePath(magic)).absoluteFilePath();
        if (QFileInfo::exists(resolved)) {
            res.mainRelPath = QDir::cleanPath(proj.relativeFilePath(resolved));
            res.candidateRoots = {res.mainRelPath};
            return res;
        }
    }

    // 2) Se il file corrente contiene già \documentclass, è lui il principale
    if (hasDocumentClass(curSrc)) {
        res.mainRelPath = currentRel;
        res.candidateRoots = {currentRel};
        return res;
    }

    // 3) Scansiona i .tex nel progetto per trovare tutti i documenti principali (\documentclass)
    QStringList allRoots;
    QStringList pending{proj.absolutePath()};
    int scanned = 0;
    while (!pending.isEmpty() && scanned < 2000) {
        const QString dir = pending.takeFirst();
        QDirIterator di(dir, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
        while (di.hasNext() && scanned < 2000) {
            di.next();
            const QFileInfo fi = di.fileInfo();
            if (fi.isDir()) {
                if (!FileExplorer::isExcludedDirName(fi.fileName()))
                    pending << fi.absoluteFilePath();
                continue;
            }
            ++scanned;
            if (fi.suffix().compare(QLatin1String("tex"), Qt::CaseInsensitive) != 0)
                continue;
            QFile f(fi.absoluteFilePath());
            if (!f.open(QIODevice::ReadOnly))
                continue;
            const QString head = QString::fromUtf8(f.read(8192));
            if (hasDocumentClass(head))
                allRoots << QDir::cleanPath(proj.relativeFilePath(fi.absoluteFilePath()));
        }
    }

    if (allRoots.isEmpty())
        return res;

    // 4) Quali documenti principali includono effettivamente currentRel?
    QStringList matchingRoots;
    for (const QString &rootRel : allRoots) {
        QSet<QString> visited;
        QStringList ordered;
        collectIncludedRecursive(projectDir, rootRel, {}, visited, ordered);
        if (visited.contains(currentRel))
            matchingRoots << rootRel;
    }

    if (matchingRoots.size() == 1) {
        res.mainRelPath = matchingRoots.first();
        res.candidateRoots = matchingRoots;
        return res;
    }

    if (matchingRoots.size() > 1) {
        res.candidateRoots = matchingRoots;
        if (!rememberedRelRoot.isEmpty() && matchingRoots.contains(rememberedRelRoot)) {
            res.mainRelPath = rememberedRelRoot;
            res.needsUserChoice = false;
        } else {
            res.mainRelPath = matchingRoots.first();
            res.needsUserChoice = true;
        }
        return res;
    }

    // Nessun root include esplicitamente questo file: se esiste una scelta ricordata valida o un solo root, usalo
    if (!rememberedRelRoot.isEmpty() && allRoots.contains(rememberedRelRoot)) {
        res.mainRelPath = rememberedRelRoot;
        res.candidateRoots = allRoots;
        return res;
    }
    if (allRoots.size() == 1) {
        res.mainRelPath = allRoots.first();
        res.candidateRoots = allRoots;
    }
    return res;
}

LatexProjectIndex indexProject(const QString &projectDir,
                               const QString &mainRelPath,
                               const QHash<QString, QByteArray> &openOverlays)
{
    LatexProjectIndex idx;
    if (projectDir.isEmpty() || mainRelPath.isEmpty())
        return idx;

    QSet<QString> visited;
    collectIncludedRecursive(projectDir, mainRelPath, openOverlays, visited, idx.includedRelFiles);

    QSet<QString> seenLabels;
    QSet<QString> seenBibFiles;
    QSet<QString> seenBibKeys;

    for (const QString &rel : idx.includedRelFiles) {
        const QString src = readTextOrOverlay(projectDir, rel, openOverlays);
        for (const QString &lbl : LatexContext::labels(src)) {
            if (!seenLabels.contains(lbl)) {
                seenLabels.insert(lbl);
                idx.labels << lbl;
            }
        }
        for (const QString &bf : LatexContext::bibliographyFiles(src))
            seenBibFiles.insert(QDir::cleanPath(bf));
    }

    for (const QString &bf : seenBibFiles) {
        const QString bibSrc = readTextOrOverlay(projectDir, bf, openOverlays);
        for (const QString &k : LatexContext::bibKeys(bibSrc)) {
            if (!seenBibKeys.contains(k)) {
                seenBibKeys.insert(k);
                idx.bibKeys << k;
            }
        }
    }

    return idx;
}

} // namespace LatexProject
