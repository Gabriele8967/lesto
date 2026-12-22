#include "LatexEditor.h"
#include "LatexProject.h"
#include "MainWindow.h"
#include "PdfView.h"
#include "PreviewController.h"
#include "SyncTex.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QTemporaryDir>
#include <QSettings>
#include <QTest>
#include <QTimer>

namespace {
bool spinUntil(const std::function<bool()> &pred, int timeoutMs)
{
    if (pred())
        return true;
    QElapsedTimer t;
    t.start();
    QEventLoop loop;
    QTimer tick;
    tick.setInterval(10);
    QObject::connect(&tick, &QTimer::timeout, &loop, [&] {
        if (pred() || t.elapsed() >= timeoutMs)
            loop.quit();
    });
    tick.start();
    loop.exec();
    return pred();
}

QString pdfText(const QString &path)
{
    QPdfDocument doc;
    if (doc.load(path) != QPdfDocument::Error::None)
        return {};
    QString all;
    for (int i = 0; i < doc.pageCount(); ++i)
        all += doc.getAllText(i).text() + '\n';
    return all;
}
} // namespace

class Phase3Tests : public QObject {
    Q_OBJECT
private slots:
    // 1. Risoluzione documento principale + ambiguità multi-root + indicizzazione cross-file
    void multiRootResolutionAndIndex()
    {
        QTemporaryDir proj;
        QDir d(proj.path());
        QVERIFY(d.mkpath("capitoli"));

        auto write = [&](const QString &rel, const QByteArray &data) {
            QFile f(d.filePath(rel));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(data);
        };
        write("tesi_a.tex", "\\documentclass{article}\\begin{document}\\input{capitoli/comune}\\end{document}\n");
        write("tesi_b.tex", "\\documentclass{article}\\begin{document}\\input{capitoli/comune}\\end{document}\n");
        write("capitoli/comune.tex", "\\section{Comune}\\label{sec:comune}\n");

        // Senza scelta ricordata: segnala ambiguità con entrambi i candidati
        auto r1 = LatexProject::resolveMainDocument(proj.path(), d.filePath("capitoli/comune.tex"));
        QVERIFY(r1.needsUserChoice);
        QCOMPARE(r1.candidateRoots.size(), 2);
        QVERIFY(r1.candidateRoots.contains("tesi_a.tex"));
        QVERIFY(r1.candidateRoots.contains("tesi_b.tex"));

        // Con scelta ricordata: risolve senza chiedere di nuovo
        auto r2 = LatexProject::resolveMainDocument(proj.path(), d.filePath("capitoli/comune.tex"), "tesi_b.tex");
        QVERIFY(!r2.needsUserChoice);
        QCOMPARE(r2.mainRelPath, QString("tesi_b.tex"));
    }

    // 2. Prova d'accettazione fase 3 (spec §9):
    //    correggere una formula nel secondo capitolo e tornare dal PDF alla riga corretta con SyncTeX!
    void secondChapterFormulaEditAndSyncTexRoundTrip()
    {
        QTemporaryDir proj;
        QDir d(proj.path());
        QVERIFY(d.mkpath("capitoli"));

        auto write = [&](const QString &rel, const QByteArray &data) {
            QFile f(d.filePath(rel));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(data);
        };
        write("main.tex",
              "\\documentclass[11pt]{article}\n"
              "\\usepackage[utf8]{inputenc}\n"
              "\\usepackage{amsmath}\n"
              "\\begin{document}\n"
              "\\input{capitoli/cap1}\n"
              "\\newpage\n"
              "\\input{capitoli/cap2}\n"
              "\\bibliographystyle{plain}\n"
              "\\bibliography{riferimenti}\n"
              "\\end{document}\n");
        write("capitoli/cap1.tex",
              "\\section{Primo capitolo}\\label{sec:primo}\n"
              "Introduzione agli automi finiti~\\cite{hopcroft2006}.\n");
        write("capitoli/cap2.tex",
              "\\section{Secondo capitolo}\\label{sec:secondo}\n"
              "Richiamiamo la Sezione~\\ref{sec:primo}.\n"
              "La formula chiave del secondo capitolo:\n"
              "\\[\n"
              "  E = m c^2 + 123\n"
              "\\]\n"
              "Fine del secondo capitolo.\n");
        write("riferimenti.bib",
              "@book{hopcroft2006,\n"
              "  author = {John E. Hopcroft},\n"
              "  title = {Introduction to Automata Theory},\n"
              "  year = {2006}\n"
              "}\n");

        MainWindow win;
        win.resize(1300, 850);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        win.openFolder(proj.path(), true);
        // Apriamo direttamente il secondo capitolo!
        win.openFile(d.filePath("capitoli/cap2.tex"), true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 4000));

        // Deve aver riconosciuto automaticamente main.tex come documento principale!
        QCOMPARE(win.currentLatexMainRelPath(), QString("main.tex"));

        // Attendi la prima compilazione dell'anteprima multi-file
        QVERIFY(spinUntil([&] {
            return win.pdfView()->hasDocument() && win.preview()->state() == PreviewController::State::Idle &&
                   win.lastShownRevision() == win.editor()->revision();
        }, 25000));
        QVERIFY(win.lastResult().ok);
        QVERIFY(pdfText(win.lastResult().pdfPath).contains("123"));

        // Completamento cross-file: \ref{ in cap2.tex vede sec:primo da cap1.tex!
        win.editor()->setCursorPosition(6, 0);
        QTest::keyClicks(win.editor(), "\\ref{sec:pri");
        QVERIFY(spinUntil([&] { return win.editor()->completionVisible(); }, 2000));
        QVERIFY(win.editor()->completionItems().contains("sec:primo"));
        QTest::keyClick(win.editor(), Qt::Key_Tab);
        QVERIFY(win.editor()->text().contains("\\ref{sec:primo}"));

        // Correggiamo la formula nel secondo capitolo (SENZA salvare su disco!)
        QString txt = win.editor()->text();
        txt.replace("E = m c^2 + 123", "E = m c^2 + 98765");
        win.editor()->setText(txt);
        QVERIFY(win.editor()->isModified());

        QVERIFY2(spinUntil([&] {
            return win.lastShownRevision() == win.editor()->revision() &&
                   win.preview()->state() == PreviewController::State::Idle;
        }, 25000), qPrintable(QString("shown=%1 edRev=%2 state=%3 ok=%4 err=%5")
                                  .arg(win.lastShownRevision())
                                  .arg(win.editor()->revision())
                                  .arg(int(win.preview()->state()))
                                  .arg(win.lastResult().ok)
                                  .arg(win.errorText())));
        QVERIFY(win.lastResult().ok);
        QVERIFY(pdfText(win.lastResult().pdfPath).contains("98765"));

        // SyncTeX forward + inverse round-trip sulla riga della formula nel secondo capitolo!
        if (SyncTexRunner::isAvailable()) {
            int formulaLine = -1;
            for (int i = 0; i < win.editor()->lines(); ++i) {
                if (win.editor()->text(i).contains("98765")) {
                    formulaLine = i + 1; // 1-based
                    break;
                }
            }
            QVERIFY(formulaLine > 0);

            SyncTexForwardResult fwd;
            bool gotFwd = false;
            connect(win.syncTex(), &SyncTexRunner::forwardReady, this, [&](const SyncTexForwardResult &r) {
                fwd = r;
                gotFwd = true;
            });
            win.syncTexForwardAt(formulaLine, 4, false);
            QVERIFY(spinUntil([&] { return gotFwd; }, 5000));
            QVERIFY2(fwd.ok, qPrintable(fwd.error));
            QCOMPARE(fwd.page1Based, 2); // il secondo capitolo è a pagina 2 dopo \newpage!

            // Spostiamo l'editor su un'altra scheda (main.tex) e facciamo SyncTeX inverse dal PDF!
            win.openFile(d.filePath("main.tex"), true, false);
            QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 4000));
            QCOMPARE(QFileInfo(win.activeTab()->filePath).fileName(), QString("main.tex"));

            SyncTexInverseResult inv;
            bool gotInv = false;
            connect(win.syncTex(), &SyncTexRunner::inverseReady, this, [&](const SyncTexInverseResult &r) {
                inv = r;
                gotInv = true;
            });
            const double cx = fwd.pdfPointRect.center().x();
            const double cy = fwd.pdfPointRect.center().y();
            win.syncTexInverseAt(fwd.page1Based, cx, cy);
            QVERIFY(spinUntil([&] { return gotInv; }, 5000));
            QVERIFY2(inv.ok, qPrintable(inv.error));
            // Deve tornare esattamente a capitoli/cap2.tex vicino alla riga della formula!
            QVERIFY2(inv.absSourcePath.endsWith("/capitoli/cap2.tex"), qPrintable(inv.absSourcePath));
            QVERIFY2(qAbs(inv.line1Based - formulaLine) <= 2,
                     qPrintable(QString("expected ~%1, got %2").arg(formulaLine).arg(inv.line1Based)));
            // E la scheda attiva deve essere tornata a cap2.tex!
            QCOMPARE(QFileInfo(win.activeTab()->filePath).fileName(), QString("cap2.tex"));
        }

        // Verifica segnalazione mappa SyncTeX vecchia in modalità OnSave
        win.preview()->setMode(PreviewController::Mode::OnSave);
        win.editor()->setCursorPosition(0, 0);
        QTest::keyClicks(win.editor(), "% nota");
        QVERIFY(win.isSyncTexMapStale());

        // Esportazione PDF completa con bibliografia risolta e nessun ausiliario nel progetto
        const QString exported = proj.path() + "/relazione_finale.pdf";
        win.setExportPathForTest(exported);
        win.exportPdf();
        QVERIFY(spinUntil([&] { return QFile::exists(exported); }, 30000));
        QVERIFY(pdfText(exported).contains("Hopcroft"));
        QVERIFY(!QFile::exists(d.filePath("main.aux")));
        QVERIFY(!QFile::exists(d.filePath("main.pdf")));
    }
};

int main(int argc, char **argv)
{
    static QTemporaryDir home;
    qputenv("XDG_CACHE_HOME", (home.path() + "/cache").toUtf8());
    qputenv("XDG_CONFIG_HOME", (home.path() + "/config").toUtf8());
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QApplication::setOrganizationName("LestoPhase3Test");
    QApplication::setApplicationName("LestoPhase3Test");
    // Queste prove riguardano l'anteprima mentre si scrive (il predefinito è "solo a richiesta").
    QSettings().setValue(QStringLiteral("latex/previewMode"), QStringLiteral("live"));
    Phase3Tests t;
    return QTest::qExec(&t, argc, argv);
}

#include "phase3_tests.moc"
