#include "MainWindow.h"
#include "SessionManager.h"
#include "ThemeManager.h"
#include "TimingLog.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QProcess>

#include <vector>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Lesto"));
    QApplication::setOrganizationName(QStringLiteral("Lesto"));
    QApplication::setApplicationVersion(QStringLiteral("0.2.0"));

    ThemeManager::instance().loadFromSettings();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Lesto — IDE per codice e LaTeX"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("path"), QStringLiteral("File o cartella progetto da aprire"));
    QCommandLineOption slow(QStringLiteral("slow-compile"),
                            QStringLiteral("Aggiunge MS millisecondi a ogni compilazione LaTeX (simulazione)."),
                            QStringLiteral("ms"), QStringLiteral("0"));
    QCommandLineOption debounce(QStringLiteral("debounce"),
                                QStringLiteral("Pausa dopo l'ultimo tasto prima dell'anteprima."),
                                QStringLiteral("ms"), QStringLiteral("120"));
    QCommandLineOption log(QStringLiteral("timing-log"),
                           QStringLiteral("File JSON Lines delle durate (predefinito ~/.cache/lesto/timings.jsonl)."),
                           QStringLiteral("path"));
    QCommandLineOption trust(QStringLiteral("trust"), QStringLiteral("Abilita subito gli strumenti per il progetto aperto."));
    QCommandLineOption sample(QStringLiteral("sample"), QStringLiteral("Apre il documento di prova LaTeX."));
    QCommandLineOption load(QStringLiteral("cpu-load"),
                            QStringLiteral("Avvia N processi che occupano la CPU, per provare la digitazione sotto carico."),
                            QStringLiteral("n"), QStringLiteral("0"));
    parser.addOptions({slow, debounce, log, trust, sample, load});
    parser.process(app);

    TimingLog::instance().open(parser.value(log));

    std::vector<QProcess *> hogs;
    for (int i = 0; i < parser.value(load).toInt(); ++i) {
        auto *p = new QProcess(&app);
        p->start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("while :; do :; done")});
        hogs.push_back(p);
    }

    const bool hadCrash = SessionManager::hadUncleanShutdown();
    SessionManager::markSessionRunning(true);

    MainWindow w;
    w.setSimulatedDelay(parser.value(slow).toInt());
    w.preview()->setBaseDebounceMs(parser.value(debounce).toInt());
    w.show();

    const QString arg = parser.positionalArguments().value(0);
    const bool trusted = parser.isSet(trust);
    if (parser.isSet(sample)) {
        w.openSampleLatexDocument();
    } else if (!arg.isEmpty()) {
        const QFileInfo fi(arg);
        if (fi.isDir())
            w.openFolder(fi.absoluteFilePath(), trusted);
        else
            w.openFile(fi.absoluteFilePath(), trusted);
    } else if (hadCrash) {
        w.recoverDraftsIfAny();
    }
    // Nessun argomento e nessun arresto anomalo: resta il foglio vuoto pronto subito (spec §2).

    const int rc = app.exec();
    for (QProcess *p : hogs) {
        p->kill();
        p->waitForFinished(1000);
    }
    SessionManager::markSessionRunning(false);
    TimingLog::instance().flush();
    return rc;
}
