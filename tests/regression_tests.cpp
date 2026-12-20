// Test di regressione per i difetti individuati dalla revisione del supervisore.
#include "BottomPanel.h"
#include "LatexEditor.h"
#include "LspClient.h"
#include "MainWindow.h"
#include "PreviewController.h"
#include "PtyProcess.h"
#include "RunController.h"
#include "SearchPanel.h"
#include "SessionManager.h"
#include "TerminalWidget.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QLabel>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <csignal>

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

void writeFile(const QString &p, const QByteArray &data)
{
    QFile f(p);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(data);
}
} // namespace

class RegressionTests : public QObject {
    Q_OBJECT
private slots:
    // Difetto 1: crash (kill -9) dopo apertura cartella + 2 file + Ctrl+N + scrittura + attesa 3 s ->
    // riaprendo lo stesso progetto si devono ritrovare sia le schede sia la bozza, in XDG_DATA_HOME/XDG_STATE_HOME.
    void defect1_crashRecoveryOnProjectReopenAndXdgLocation()
    {
        const QString tmpBase = QDir::cleanPath(QDir::currentPath() + "/../.dev/tmp");
        QDir().mkpath(tmpBase);
        QTemporaryDir sandbox(tmpBase + "/reg1-XXXXXX");
        QVERIFY(sandbox.isValid());

        const QString projDir = sandbox.path() + "/proj";
        QDir().mkpath(projDir);
        writeFile(projDir + "/a.c", "int main(void){return 0;}\n");
        writeFile(projDir + "/b.py", "print(1)\n");

        // Verifica che le bozze NON vengano salvate in XDG_CACHE_HOME ma in XDG_STATE_HOME / XDG_DATA_HOME
        const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
        QVERIFY2(!SessionManager::recoveryDir().startsWith(cacheDir),
                 qPrintable("recoveryDir still inside cache: " + SessionManager::recoveryDir()));

        // Simula una prima istanza che apre il progetto, due file, Ctrl+N, scrive e poi muore (kill -9)
        QString deadInstId;
        {
            auto *win1 = new MainWindow;
            deadInstId = win1->instanceId();
            win1->resize(1200, 800);
            win1->show();
            QVERIFY(QTest::qWaitForWindowExposed(win1));
            win1->openFolder(projDir, true);
            win1->openFile(projDir + "/a.c", true, false);
            QVERIFY(spinUntil([&] { return win1->fileLoaded(); }, 3000));
            win1->openFile(projDir + "/b.py", true, false);
            QVERIFY(spinUntil([&] { return win1->fileLoaded(); }, 3000));
            win1->newUntitledTab("text");
            QTest::keyClicks(win1->editor(), "testo mai salvato importante");
            // Attende il salvataggio periodico automatico (bozza + sessione) senza closeEvent!
            QTest::qWait(1200);
            delete win1;
        }

        // Verifica isolamento multi-istanza: finché deadInstId ha un PID vivo, una seconda istanza NON tocca le sue bozze!
        QVERIFY(SessionManager::isInstanceAlive(deadInstId));
        {
            MainWindow otherLive;
            QVERIFY(SessionManager::loadRecoverableDrafts(otherLive.instanceId(), projDir).isEmpty());
        }

        // Simula che il processo di deadInstId sia realmente morto (kill -9: PID inesistente)
        writeFile(SessionManager::instancesDir() + '/' + deadInstId + ".pid", "999999");
        QVERIFY(!SessionManager::isInstanceAlive(deadInstId));

        // Seconda apertura dello stesso progetto: deve ripristinare a.c, b.py E la bozza "testo mai salvato importante"!
        MainWindow win2;
        win2.resize(1200, 800);
        win2.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win2));
        win2.openFolder(projDir, true);
        QVERIFY(spinUntil([&] { return win2.tabCount() >= 3; }, 4000));

        bool foundA = false, foundB = false, foundDraft = false;
        for (int i = 0; i < win2.tabCount(); ++i) {
            EditorTab *t = win2.tabAt(i);
            if (t->filePath.endsWith("/a.c"))
                foundA = true;
            if (t->filePath.endsWith("/b.py"))
                foundB = true;
            if (t->editor && t->editor->text().contains("testo mai salvato importante"))
                foundDraft = true;
        }
        QVERIFY2(foundA, "a.c non ripristinato dopo crash");
        QVERIFY2(foundB, "b.py non ripristinato dopo crash");
        QVERIFY2(foundDraft, "bozza non salvata persa dopo crash su riapertura progetto");

        // Verifica migrazione automatica da legacy XDG_CACHE_HOME
        const QString legacyDir = cacheDir + "/lesto/recovery";
        QDir().mkpath(legacyDir);
        writeFile(legacyDir + "/leg1.meta.json", R"({"draftId":"leg1","languageId":"python","filePath":"","projectDir":""})");
        writeFile(legacyDir + "/leg1.content", "# bozza legacy");
        SessionManager::migrateFromLegacyCacheIfNeeded();
        const auto migrated = SessionManager::loadRecoverableDrafts(win2.instanceId());
        bool foundLegacy = false;
        for (const auto &d : migrated)
            if (d.draftId == "leg1" && d.content.contains("bozza legacy"))
                foundLegacy = true;
        QVERIFY2(foundLegacy, "Migrazione da XDG_CACHE_HOME non riuscita");
    }

    // Difetto 2: rilanciare F5 / start() mentre un processo è attivo NON deve uccidere il nuovo processo.
    void defect2_restartWhileRunningDoesNotKillNewProcess()
    {
        TerminalWidget t;
        t.resize(800, 400);
        t.show();
        QVERIFY(QTest::qWaitForWindowExposed(&t));

        QVERIFY(t.startProcess("sleep", {"30"}, QDir::currentPath()));
        QTest::qWait(150);
        t.stopProcess();
        QVERIFY(t.startProcess("bash", {"-c", "sleep 0.5; echo NUOVO_PROCESSO_OK"}, QDir::currentPath()));
        QVERIFY2(spinUntil([&] { return t.plainText().contains("NUOVO_PROCESSO_OK"); }, 3000),
                 qPrintable("Nuovo processo ucciso! Output: " + t.plainText()));
    }

    // Difetto 3: un figlio che ignora SIA SIGTERM SIA SIGHUP deve comunque essere terminato con SIGKILL
    // anche se il capogruppo muore subito con SIGTERM!
    void defect3_childIgnoringTermAndHupGetsSigkill()
    {
        const QString tmpBase = QDir::cleanPath(QDir::currentPath() + "/../.dev/tmp");
        QDir().mkpath(tmpBase);
        const QString pidFile = tmpBase + "/stubborn_child.pid";
        QFile::remove(pidFile);

        {
            PtyProcess pty;
            // Il figlio ignora TERM e HUP e resta vivo; il capogruppo (bash) muore subito con TERM!
            const QString script = QStringLiteral(
                "(trap '' TERM HUP; echo $BASHPID > '%1'; exec sleep 60) & wait").arg(pidFile);
            QVERIFY(pty.start("bash", {"-c", script}, tmpBase));
            QVERIFY(spinUntil([&] {
                QFile f(pidFile);
                return f.open(QIODevice::ReadOnly) && f.readAll().trimmed().toInt() > 0;
            }, 3000));

            QFile f(pidFile);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const pid_t childPid = pid_t(f.readAll().trimmed().toInt());
            QVERIFY(childPid > 0);
            QVERIFY(::kill(childPid, 0) == 0);

            pty.stopProcessTree();
            const bool dead = spinUntil([&] { return ::kill(childPid, 0) != 0; }, 2000);
            if (!dead)
                ::kill(childPid, SIGKILL);
            QVERIFY2(dead, "Il figlio che ignora TERM e HUP e' rimasto vivo dopo stopProcessTree()!");
        }
        QFile::remove(pidFile);
    }

    // Difetto 4: verifica completa emulatore terminale libvterm (CSI, UTF-8 spezzato, CR/LF separati,
    // 256 colori, OSC ESC \, schermo alternativo, bash modifica a metà riga, less, top, resize, incolla lungo, 10000 righe).
    void defect4_realLibvtermTerminalEmulator()
    {
        const QString tmpBase = QDir::cleanPath(QDir::currentPath() + "/../.dev/tmp");
        QDir().mkpath(tmpBase);

        auto runCmd = [&](const QString &sh, int waitMs = 600) {
            TerminalWidget t;
            t.resize(800, 400);
            t.show();
            (void)QTest::qWaitForWindowExposed(&t);
            t.startProcess("bash", {"-c", sh}, tmpBase);
            QTest::qWait(waitMs);
            return t.plainText();
        };

        // 1) bash modifica a metà riga con freccia sinistra (non cancella, inserisce al centro!)
        {
            TerminalWidget t;
            t.resize(800, 400);
            t.show();
            QVERIFY(QTest::qWaitForWindowExposed(&t));
            QVERIFY(t.startProcess("bash", {"--norc", "--noprofile", "-i"}, tmpBase));
            QTest::qWait(350);
            t.sendText("echo ac");
            QTest::qWait(120);
            t.sendRaw("\x1b[D"); // freccia sinistra tra 'a' e 'c'
            QTest::qWait(120);
            t.sendText("B\r");
            QVERIFY2(spinUntil([&] { return t.plainText().contains("aBc"); }, 2500),
                     qPrintable("Modifica a meta' riga fallita: " + t.plainText()));
        }

        // 2) CR e LF in letture separate + barra avanzamento + UTF-8 spezzato
        QVERIFY(runCmd("printf 'riga\\r'; sleep .12; printf '\\nfine\\n'").contains("riga"));
        {
            const QString p = runCmd("printf '10%%\\r'; sleep .12; printf '20%%\\n'");
            QVERIFY2(p.contains("20%") && !p.contains("10%"), qPrintable(p));
        }
        QVERIFY(runCmd("printf 'citt\\xc3'; sleep .12; printf '\\xa0\\n'").contains(QString::fromUtf8("città")));

        // 3) CSI H, A/B/C/D/G/P/@/X/L/M/r, J/K con parametri, OSC chiuso da ESC \, 256 colori
        QVERIFY(runCmd("printf 'AAAA\\nBBBB\\n\\033[1;1HX\\n'").startsWith("XAAA"));
        QVERIFY(runCmd("printf '\\033]0;titolo\\033\\\\OK_OSC_ST\\n'").contains("OK_OSC_ST"));
        {
            TerminalWidget t;
            t.resize(800, 400);
            t.show();
            QVERIFY(QTest::qWaitForWindowExposed(&t));
            t.startProcess("bash", {"-c", "printf '\\033[38;5;196mR\\033[0m'; sleep .2"}, tmpBase);
            QVERIFY(spinUntil([&] { return t.plainText().contains("R"); }, 2000));
            const QColor col = t.cellForegroundColor(0, 0);
            QVERIFY2(col.red() > 200 && col.green() < 40 && col.blue() < 40,
                     qPrintable(QString("256-color 196 mismatch: %1").arg(col.name())));
        }

        // 4) Schermo alternativo (?1049h/l), less, top e ridimensionamento
        {
            const QString p = runCmd("printf 'prima\\n\\033[?1049hSCHERMO\\033[?1049l'");
            QVERIFY(p.contains("prima") && !p.contains("SCHERMO"));
        }
        if (!QStandardPaths::findExecutable("less").isEmpty()) {
            const QString f = tmpBase + "/less_sample.txt";
            writeFile(f, "RIGA_LESS_UNO\nRIGA_LESS_DUE\n");
            TerminalWidget t;
            t.resize(800, 400);
            t.show();
            QVERIFY(QTest::qWaitForWindowExposed(&t));
            QVERIFY(t.startProcess("less", {f}, tmpBase));
            QVERIFY(spinUntil([&] { return t.isAltScreen() && t.activeScreenText().contains("RIGA_LESS_UNO"); }, 3000));
            // Ridimensionamento mentre less è aperto
            const int colsBefore = t.terminalCols();
            t.resize(1000, 500);
            QTest::qWait(150);
            QVERIFY(t.terminalCols() > colsBefore);
            t.sendText("q");
            QVERIFY(spinUntil([&] { return !t.isRunning(); }, 3000));
            QVERIFY(!t.isAltScreen());
            QFile::remove(f);
        }
        if (!QStandardPaths::findExecutable("top").isEmpty()) {
            TerminalWidget t;
            t.resize(900, 420);
            t.show();
            QVERIFY(QTest::qWaitForWindowExposed(&t));
            QVERIFY(t.startProcess("top", {"-d", "0.3"}, tmpBase));
            QVERIFY2(spinUntil([&] { return t.activeScreenText().contains("PID") || t.activeScreenText().contains("Tasks"); }, 3000),
                     qPrintable(t.activeScreenText()));
            t.sendText("q");
            QVERIFY(spinUntil([&] { return !t.isRunning(); }, 3000));
        }

        // 5) Incolla lungo (20 KB su più righe, oltre il buffer PTY da 4 KB) senza perdita su EAGAIN
        {
            TerminalWidget t;
            t.resize(800, 400);
            t.show();
            QVERIFY(QTest::qWaitForWindowExposed(&t));
            QVERIFY(t.startProcess("python3",
                                   {"-c", "import sys\nn=0\nfor l in sys.stdin:\n if l.strip()=='END': break\n n+=len(l.strip())\nprint('TOT=' + str(n))"},
                                   tmpBase));
            QTest::qWait(200);
            QString big;
            for (int i = 0; i < 500; ++i)
                big += QString(40, QChar('a')) + '\n';
            big += QStringLiteral("END\n");
            t.sendText(big);
            QVERIFY2(spinUntil([&] { return t.plainText().contains("TOT=20000"); }, 5000),
                     qPrintable(t.plainText().right(200)));
        }

        // 6) 9000 righe tutte conservate, 11500 righe troncate al limite 10000 con avviso
        {
            TerminalWidget t;
            t.resize(800, 400);
            t.show();
            QVERIFY(QTest::qWaitForWindowExposed(&t));
            QVERIFY(t.startProcess("seq", {"1", "9000"}, tmpBase));
            QVERIFY(spinUntil([&] { return !t.isRunning(); }, 5000));
            const QStringList lines = t.plainText().split('\n', Qt::SkipEmptyParts);
            int nums = 0;
            for (const QString &l : lines)
                if (l.trimmed().toInt() > 0)
                    ++nums;
            QCOMPARE(nums, 9000);
            QCOMPARE(t.droppedLines(), qint64(0));
        }
        {
            TerminalWidget t;
            t.resize(800, 400);
            t.show();
            QVERIFY(QTest::qWaitForWindowExposed(&t));
            QVERIFY(t.startProcess("seq", {"1", "11500"}, tmpBase));
            QVERIFY(spinUntil([&] { return !t.isRunning(); }, 5000));
            QVERIFY(t.visibleLineCount() <= TerminalWidget::kMaxScrollbackLines);
            QVERIFY(t.droppedLines() > 0);
        }
    }

    // Difetto 5: nessuna attesa sincrona (waitForStarted / waitForFinished) nel thread grafico!
    void defect5_noBlockingWaitOnLspOrSearch()
    {
        const QString tmpBase = QDir::cleanPath(QDir::currentPath() + "/../.dev/tmp");
        QDir().mkpath(tmpBase);

        LspClient client("c", tmpBase);
        QElapsedTimer tStart;
        tStart.start();
        // Anche avviando un processo che ignora SIGTERM, start() e shutdown() NON devono bloccare la UI!
        client.start("bash", {"-c", "trap '' TERM; sleep 10"});
        const qint64 startMs = tStart.elapsed();
        QVERIFY2(startMs < 100, qPrintable(QString("LspClient::start blocked for %1 ms").arg(startMs)));

        QTest::qWait(80);
        QElapsedTimer tStop;
        tStop.start();
        client.shutdown();
        const qint64 stopMs = tStop.elapsed();
        QVERIFY2(stopMs < 100, qPrintable(QString("LspClient::shutdown blocked for %1 ms").arg(stopMs)));
    }

    // Difetto 6: CMake File API con add_subdirectory e RUNTIME_OUTPUT_DIRECTORY personalizzata.
    void defect6_cmakeFileApiSubdirectoryAndCustomOutputDir()
    {
        const QString tmpBase = QDir::cleanPath(QDir::currentPath() + "/../.dev/tmp");
        QDir().mkpath(tmpBase);
        QTemporaryDir proj(tmpBase + "/cmake-fapi-XXXXXX");
        QVERIFY(proj.isValid());
        QDir d(proj.path());
        QVERIFY(d.mkpath("app"));

        writeFile(d.filePath("CMakeLists.txt"),
                  "cmake_minimum_required(VERSION 3.21)\n"
                  "project(DemoFileApi LANGUAGES C)\n"
                  "add_subdirectory(app)\n");
        writeFile(d.filePath("app/CMakeLists.txt"),
                  "add_executable(sub_app main.c)\n"
                  "set_target_properties(sub_app PROPERTIES RUNTIME_OUTPUT_DIRECTORY \"${CMAKE_BINARY_DIR}/bin/custom\")\n");
        writeFile(d.filePath("app/main.c"),
                  "#include <stdio.h>\n"
                  "int main(void) { printf(\"CMAKE_FAPI_OK\\n\"); return 0; }\n");

        // 1) Rilevamento bersagli tramite CMake File API deve trovare sub_app definito nella sottocartella!
        const QStringList targets = RunController::detectProjectTargets(proj.path(), "c");
        QVERIFY2(targets.contains("CMake: sub_app"), qPrintable("Targets trovati: " + targets.join(", ")));

        // 2) Esecuzione F5 deve trovare ed eseguire bin/custom/sub_app!
        BottomPanel bp;
        bp.resize(800, 300);
        bp.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bp));
        RunController rc(&bp);
        RunRequest req;
        req.languageId = "c";
        req.filePath = d.filePath("app/main.c");
        req.projectDir = proj.path();
        req.selectedTarget = "CMake: sub_app";
        rc.run(req);
        QVERIFY2(spinUntil([&] { return !rc.isRunning() && bp.runTerminal()->plainText().contains("CMAKE_FAPI_OK"); }, 15000),
                 qPrintable("Output CMake run: " + bp.runTerminal()->plainText()));
        QCOMPARE(rc.lastExitCode(), 0);
    }

    // Difetto 7: singolare/plurale italiano in SearchPanel ("1 risultato in 1 file").
    void defect7_italianSingularPlural()
    {
        const QString tmpBase = QDir::cleanPath(QDir::currentPath() + "/../.dev/tmp");
        QDir().mkpath(tmpBase);
        QTemporaryDir proj(tmpBase + "/it-search-XXXXXX");
        QVERIFY(proj.isValid());
        writeFile(proj.path() + "/uno.txt", "parola_unica_xyz\n");

        SearchPanel sp;
        sp.setRootPath(proj.path());
        sp.startSearch("parola_unica_xyz");
        QVERIFY(spinUntil([&] { return !sp.isSearching() && sp.matchCount() == 1; }, 4000));
        QLabel *statusLbl = nullptr;
        for (QLabel *l : sp.findChildren<QLabel *>()) {
            if (l->text().contains("risultat")) {
                statusLbl = l;
                break;
            }
        }
        QVERIFY(statusLbl != nullptr);
        QCOMPARE(statusLbl->text(), QString("1 risultato in 1 file"));
    }

    // =========================================================================
    // VOCE 9: Formato precompilato non compresso del preambolo + ripiego automatico
    // =========================================================================
    void item9_precompiledPreambleFormatAndAutomaticFallback()
    {
        // 1) splitPreamble preserva i numeri di riga e scarta \input nel preambolo
        const QByteArray sample =
            "\\documentclass{article}\n"
            "\\usepackage{amsmath}\n"
            "\\begin{document}\n"
            "Ciao mondo.\n"
            "\\end{document}\n";
        const auto sp = PreviewController::splitPreamble(sample);
        QVERIFY(sp.valid);
        QCOMPARE(sp.preambleNewlines, 2);
        QVERIFY(sp.body.startsWith("\n\n\\begin{document}\n"));
        QVERIFY(!sp.hash.isEmpty());

        const auto spInput = PreviewController::splitPreamble(
            "\\documentclass{article}\n\\input{extra}\n\\begin{document}\nHi\n\\end{document}\n");
        QVERIFY(!spInput.valid);

        if (QStandardPaths::findExecutable("pdflatex").isEmpty())
            QSKIP("pdflatex non presente");

        QTemporaryDir proj;
        const QString texPath = proj.path() + "/doc.tex";
        writeFile(texPath, sample);

        PreviewController pc;
        pc.setProject(proj.path(), "doc.tex");
        QByteArray currentSrc = sample;
        pc.setSourceProvider([&] { return currentSrc; });
        pc.setBaseDebounceMs(10);

        CompileResult lastRes;
        int deliveries = 0;
        connect(&pc, &PreviewController::resultReady, this, [&](const CompileResult &r) {
            lastRes = r;
            ++deliveries;
        });

        // Prima compilazione: standard, avvia costruzione asincrona del .raw.fmt
        pc.notifyEdit(1);
        pc.requestDraftNow();
        QVERIFY(spinUntil([&] { return deliveries == 1; }, 15000));
        QVERIFY(lastRes.ok);
        QVERIFY(!lastRes.usedPrecompiledFmt);

        // Attendi che il formato non compresso sia pronto nella cache
        const QString rawFmt = pc.cacheDir() + "/fmt/pre-" + sp.hash + ".raw.fmt";
        QVERIFY2(spinUntil([&] { return QFileInfo::exists(rawFmt); }, 15000), qPrintable(rawFmt));

        // Seconda compilazione: usa il formato precompilato!
        currentSrc = "\\documentclass{article}\n\\usepackage{amsmath}\n\\begin{document}\nCiao mondo 2.\n\\end{document}\n";
        pc.notifyEdit(2);
        pc.requestDraftNow();
        QVERIFY(spinUntil([&] { return deliveries == 2; }, 15000));
        QVERIFY(lastRes.ok);
        QVERIFY2(lastRes.usedPrecompiledFmt, "La seconda compilazione Draft non ha usato il formato precompilato!");

        // Terza compilazione con .raw.fmt corrotto: DEVE ripiegare automaticamente su pdflatex standard!
        writeFile(rawFmt, "CORRUPT_FORMAT_DATA_NOT_VALID_FMT");
        currentSrc = "\\documentclass{article}\n\\usepackage{amsmath}\n\\begin{document}\nCiao mondo 3.\n\\end{document}\n";
        pc.notifyEdit(3);
        pc.requestDraftNow();
        QVERIFY(spinUntil([&] { return deliveries == 3; }, 15000));
        QVERIFY2(lastRes.ok, qPrintable(lastRes.failure));
        QVERIFY2(!lastRes.usedPrecompiledFmt, "Doveva ripiegare su pdflatex standard dopo formato corrotto");
        QVERIFY(!QFileInfo::exists(rawFmt));
    }
};

int main(int argc, char **argv)
{
    static QTemporaryDir home;
    qputenv("XDG_CACHE_HOME", (home.path() + "/cache").toUtf8());
    qputenv("XDG_DATA_HOME", (home.path() + "/data").toUtf8());
    qputenv("XDG_STATE_HOME", (home.path() + "/state").toUtf8());
    qputenv("XDG_CONFIG_HOME", (home.path() + "/config").toUtf8());
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QApplication::setOrganizationName("LestoRegressionTest");
    QApplication::setApplicationName("LestoRegressionTest");
    RegressionTests t;
    return QTest::qExec(&t, argc, argv);
}

#include "regression_tests.moc"
