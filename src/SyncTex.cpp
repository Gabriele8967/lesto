#include "SyncTex.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

SyncTexRunner::SyncTexRunner(QObject *parent) : QObject(parent) {}

bool SyncTexRunner::isAvailable()
{
    return !QStandardPaths::findExecutable(QStringLiteral("synctex")).isEmpty();
}

SyncTexForwardResult SyncTexRunner::parseViewOutput(const QString &stdoutText)
{
    SyncTexForwardResult res;
    int page = 0;
    double h = 0, v = 0, w = 80, H = 12;
    bool gotPage = false, gotH = false, gotV = false;

    for (const QString &rawLine : stdoutText.split('\n')) {
        const QString line = rawLine.trimmed();
        if (line.startsWith(QLatin1String("Page:"))) {
            page = line.mid(5).trimmed().toInt();
            gotPage = page > 0;
        } else if (line.startsWith(QLatin1String("h:"))) {
            h = line.mid(2).trimmed().toDouble();
            gotH = true;
        } else if (line.startsWith(QLatin1String("v:"))) {
            v = line.mid(2).trimmed().toDouble();
            gotV = true;
        } else if (line.startsWith(QLatin1String("W:"))) {
            w = qMax(12.0, line.mid(2).trimmed().toDouble());
        } else if (line.startsWith(QLatin1String("H:"))) {
            H = qMax(10.0, line.mid(2).trimmed().toDouble());
        }
        if (gotPage && gotH && gotV && line.startsWith(QLatin1String("before:")))
            break; // primo blocco utile trovato
    }

    if (gotPage && gotH && gotV) {
        res.ok = true;
        res.page1Based = page;
        res.pdfPointRect = QRectF(h, qMax(0.0, v - H), w, H);
    } else {
        res.error = QStringLiteral("Nessuna corrispondenza SyncTeX trovata nel PDF.");
    }
    return res;
}

SyncTexInverseResult SyncTexRunner::parseEditOutput(const QString &stdoutText,
                                                    const QString &mirrorSrcDir,
                                                    const QString &projectDir)
{
    SyncTexInverseResult res;
    QString input;
    int line = 0;
    int col = 0;

    for (const QString &rawLine : stdoutText.split('\n')) {
        const QString l = rawLine.trimmed();
        if (l.startsWith(QLatin1String("Input:"))) {
            input = l.mid(6).trimmed();
        } else if (l.startsWith(QLatin1String("Line:"))) {
            line = l.mid(5).trimmed().toInt();
        } else if (l.startsWith(QLatin1String("Column:"))) {
            col = qMax(0, l.mid(7).trimmed().toInt());
        }
    }

    if (input.isEmpty() || line <= 0) {
        res.error = QStringLiteral("Nessuna corrispondenza SyncTeX trovata nel sorgente.");
        return res;
    }

    // Mappa il percorso della copia privata (<cache>/src/<rel>) al file reale del progetto!
    QString cleanInput = QDir::cleanPath(input);
    // Rimuove eventuali "/./" inseriti da pdfLaTeX
    cleanInput.replace(QLatin1String("/./"), QLatin1String("/"));
    const QString normMirror = QDir(mirrorSrcDir).absolutePath();
    const QString normProj = QDir(projectDir).absolutePath();

    QString mapped = cleanInput;
    if (!normMirror.isEmpty() && cleanInput.startsWith(normMirror + '/')) {
        const QString rel = cleanInput.mid(normMirror.size() + 1);
        mapped = QDir(normProj).filePath(rel);
    } else if (!QFileInfo(cleanInput).isAbsolute() && !normProj.isEmpty()) {
        mapped = QDir(normProj).filePath(cleanInput);
    }

    res.ok = true;
    res.absSourcePath = QFileInfo(mapped).absoluteFilePath();
    res.line1Based = line;
    res.col0Based = col;
    return res;
}

void SyncTexRunner::forwardSearch(const QString &projectDir,
                                  const QString &mirrorSrcDir,
                                  const QString &pdfPath,
                                  const QString &sourceAbsPath,
                                  int line1Based,
                                  int col0Based)
{
    const QString exe = QStandardPaths::findExecutable(QStringLiteral("synctex"));
    if (exe.isEmpty() || pdfPath.isEmpty()) {
        SyncTexForwardResult r;
        r.error = exe.isEmpty() ? tr("Comando synctex non disponibile.") : tr("Nessun PDF compilato.");
        emit forwardReady(r);
        return;
    }

    // Traduce sourceAbsPath nel percorso corrispondente dentro la copia privata compilata
    QString mirrorSource = sourceAbsPath;
    if (!projectDir.isEmpty() && !mirrorSrcDir.isEmpty()) {
        const QString rel = QDir(projectDir).relativeFilePath(QFileInfo(sourceAbsPath).absoluteFilePath());
        if (!rel.startsWith(QLatin1String("..")))
            mirrorSource = QDir(mirrorSrcDir).filePath(rel);
    }

    auto *p = new QProcess(this);
    p->setProgram(exe);
    p->setArguments({
        QStringLiteral("view"),
        QStringLiteral("-i"),
        QStringLiteral("%1:%2:%3").arg(qMax(1, line1Based)).arg(qMax(0, col0Based)).arg(mirrorSource),
        QStringLiteral("-o"),
        pdfPath,
    });
    connect(p, &QProcess::finished, this, [this, p](int, QProcess::ExitStatus) {
        const QString out = QString::fromUtf8(p->readAllStandardOutput());
        p->deleteLater();
        emit forwardReady(parseViewOutput(out));
    });
    p->start();
}

void SyncTexRunner::inverseSearch(const QString &projectDir,
                                  const QString &mirrorSrcDir,
                                  const QString &pdfPath,
                                  int page1Based,
                                  double xPt,
                                  double yPt)
{
    const QString exe = QStandardPaths::findExecutable(QStringLiteral("synctex"));
    if (exe.isEmpty() || pdfPath.isEmpty()) {
        SyncTexInverseResult r;
        r.error = exe.isEmpty() ? tr("Comando synctex non disponibile.") : tr("Nessun PDF compilato.");
        emit inverseReady(r);
        return;
    }

    auto *p = new QProcess(this);
    p->setProgram(exe);
    p->setArguments({
        QStringLiteral("edit"),
        QStringLiteral("-o"),
        QStringLiteral("%1:%2:%3:%4")
            .arg(qMax(1, page1Based))
            .arg(xPt, 0, 'f', 2)
            .arg(yPt, 0, 'f', 2)
            .arg(pdfPath),
    });
    connect(p, &QProcess::finished, this, [this, p, mirrorSrcDir, projectDir](int, QProcess::ExitStatus) {
        const QString out = QString::fromUtf8(p->readAllStandardOutput());
        p->deleteLater();
        emit inverseReady(parseEditOutput(out, mirrorSrcDir, projectDir));
    });
    p->start();
}
