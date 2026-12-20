#include "MainWindow.h"
#include "TimingLog.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>

#include <vector>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("Lesto");
    QApplication::setOrganizationName("Lesto");
    QApplication::setApplicationVersion("0.1.0-fase0");

    QCommandLineParser parser;
    parser.setApplicationDescription("Lesto, fase 0: editor LaTeX con anteprima PDF affiancata");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument("file", "Documento .tex da aprire (predefinito: documento di prova)");
    QCommandLineOption slow("slow-compile", "Aggiunge MS millisecondi a ogni compilazione (simulazione).", "ms", "0");
    QCommandLineOption debounce("debounce", "Pausa dopo l'ultimo tasto prima dell'anteprima.", "ms", "120");
    QCommandLineOption log("timing-log", "File JSON Lines delle durate (predefinito ~/.cache/lesto/timings.jsonl).", "path");
    QCommandLineOption trust("trust", "Abilita subito la compilazione per il progetto aperto.");
    QCommandLineOption load("cpu-load", "Avvia N processi che occupano la CPU, per provare la digitazione sotto carico.", "n", "0");
    parser.addOptions({slow, debounce, log, trust, load});
    parser.process(app);

    TimingLog::instance().open(parser.value(log));

    // Carico artificiale della CPU (processi separati, come un compilatore).
    std::vector<QProcess *> hogs;
    for (int i = 0; i < parser.value(load).toInt(); ++i) {
        auto *p = new QProcess(&app);
        p->start("/bin/sh", {"-c", "while :; do :; done"});
        hogs.push_back(p);
    }

    MainWindow w;
    w.setSimulatedDelay(parser.value(slow).toInt());
    w.preview()->setBaseDebounceMs(parser.value(debounce).toInt());
    w.show();

    QString file = parser.positionalArguments().value(0);
    bool trusted = parser.isSet(trust);
    if (file.isEmpty()) {
        // Documento di prova: copiato una volta in ~/.local/share/Lesto/Lesto/esempio, così è modificabile.
        const QString dest = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/esempio";
        QString src = QStringLiteral(LESTO_SOURCE_SAMPLES_DIR);
        if (!QFileInfo::exists(src + "/dimostrazione.tex"))
            src = QStringLiteral(LESTO_INSTALLED_SAMPLES_DIR);
        QDir().mkpath(dest);
        for (const QString &f : {QStringLiteral("dimostrazione.tex"), QStringLiteral("riferimenti.bib")})
            if (!QFileInfo::exists(dest + '/' + f))
                QFile::copy(src + '/' + f, dest + '/' + f);
        for (const QString &f : {QStringLiteral("dimostrazione.tex"), QStringLiteral("riferimenti.bib")})
            QFile(dest + '/' + f).setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther);
        file = dest + "/dimostrazione.tex";
        trusted = true; // file scritti da Lesto stesso
    }
    w.openFile(file, trusted);

    const int rc = app.exec();
    for (QProcess *p : hogs) {
        p->kill();
        p->waitForFinished(1000);
    }
    TimingLog::instance().flush();
    return rc;
}
