#include "MainWindow.h"
#include "MemoryTrim.h"
#include "SessionManager.h"
#include "ThemeManager.h"
#include "TimingLog.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QIcon>
#include <QLibraryInfo>
#include <QLocale>
#ifdef __APPLE__
#include <QPainter>
#include <QPixmap>
#include <QSvgRenderer>
#endif
#include <QProcess>
#include <QTranslator>

#include <vector>

int main(int argc, char **argv)
{
    MemoryTrim::tuneAllocator();
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Lesto"));
    QApplication::setOrganizationName(QStringLiteral("Lesto"));
    QApplication::setApplicationVersion(QStringLiteral("0.2.0"));
    // Collega le finestre al file lesto.desktop (icona e raggruppamento corretti nella barra, anche su Wayland)
    // e usa l'icona installata nel tema, con quella incorporata come ripiego quando Lesto non è installato.
    QGuiApplication::setDesktopFileName(QStringLiteral("lesto"));
#ifdef __APPLE__
    {
        // Le icone del Dock di macOS usano un margine trasparente di ~10% attorno allo squircle
        // (824x824 su canvas 1024x1024); lesto.svg riempie il 100% del viewBox per Linux.
        QIcon macIcon;
        QSvgRenderer svg(QStringLiteral(":/app/lesto.svg"));
        for (int sz : {128, 256, 512}) {
            QPixmap pm(sz, sz);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing, true);
            const qreal pad = sz * 0.098;
            svg.render(&p, QRectF(pad, pad, sz - 2.0 * pad, sz - 2.0 * pad));
            macIcon.addPixmap(pm);
        }
        QApplication::setWindowIcon(macIcon);
    }
#else
    QApplication::setWindowIcon(QIcon::fromTheme(QStringLiteral("lesto"), QIcon(QStringLiteral(":/app/lesto.svg"))));
#endif

    // Carica le traduzioni italiane standard di Qt (dialoghi, QFileDialog, QMessageBox, QDialogButtonBox)
    QTranslator qtTranslator;
    const QStringList transDirs{
        QLibraryInfo::path(QLibraryInfo::TranslationsPath),
        QStringLiteral("/usr/share/qt6/translations"),
    };
    for (const QString &dir : transDirs) {
        if (qtTranslator.load(QStringLiteral("qtbase_it"), dir)) {
            app.installTranslator(&qtTranslator);
            break;
        }
    }

    // Migra eventuali dati/bozze legacy dalla cache a XDG_STATE_HOME / XDG_DATA_HOME
    SessionManager::migrateFromLegacyCacheIfNeeded();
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
        if (fi.isDir()) {
            // openFolder ripristina sessione + recupera eventuali bozze del progetto
            w.openFolder(fi.absoluteFilePath(), trusted);
        } else {
            w.openFile(fi.absoluteFilePath(), trusted);
            w.recoverDraftsIfAny(fi.absolutePath(), fi.absoluteFilePath());
        }
    } else {
        // Avvio senza argomenti: recupera eventuali bozze non ancora recuperate da istanze terminate
        w.recoverDraftsIfAny();
    }

    const int rc = app.exec();
    for (QProcess *p : hogs) {
        p->kill();
        p->waitForFinished(1000);
    }
    TimingLog::instance().flush();
    return rc;
}
