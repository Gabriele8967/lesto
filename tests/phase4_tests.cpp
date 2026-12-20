#include "DiffView.h"
#include "GitClient.h"
#include "GitPanel.h"
#include "MainWindow.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QListWidget>
#include <QProcess>
#include <QTemporaryDir>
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

QString runGitSync(const QString &cwd, const QStringList &args, bool *okOut = nullptr)
{
    QProcess p;
    p.setWorkingDirectory(cwd);
    p.start("git", args);
    p.waitForFinished(10000);
    if (okOut)
        *okOut = (p.exitCode() == 0);
    return QString::fromUtf8(p.readAllStandardOutput() + p.readAllStandardError());
}

void writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(data);
}
} // namespace

class Phase4Tests : public QObject {
    Q_OBJECT
private slots:
    // Prova d'accettazione fase 4 (spec §5, §9):
    // - repository locale temporaneo in .dev/tmp;
    // - stato porcelain v2, spunta parziale (conservata), diff preparate vs non preparate;
    // - commit parziale, rami e conflitto checkout con elenco file;
    // - push respinto -> commit locale conservato, pulsante diventa "Riprova pubblicazione";
    // - Aggiorna (ff-only) su rami divergenti -> stato conservato e opzioni spiegate!
    void partialCommitBranchesRejectedPushAndDivergedUpdate()
    {
        const QString tmpBase = QDir::cleanPath(QDir::currentPath() + "/../.dev/tmp");
        QDir().mkpath(tmpBase);
        // Impedisce a git di risalire al repository padre del progetto durante il test di init
        qputenv("GIT_CEILING_DIRECTORIES", tmpBase.toUtf8());
        QTemporaryDir sandbox(tmpBase + "/git-test-XXXXXX");
        QVERIFY(sandbox.isValid());

        const QString bareDir = sandbox.path() + "/remote.git";
        const QString repoA = sandbox.path() + "/work_a";
        const QString repoB = sandbox.path() + "/work_b";
        QDir().mkpath(bareDir);
        QDir().mkpath(repoA);

        bool ok = false;
        runGitSync(bareDir, {"init", "--bare", "-b", "main"}, &ok);
        QVERIFY(ok);

        // Inizializza repoA tramite Lesto GitPanel!
        MainWindow win;
        win.resize(1300, 820);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        win.openFolder(repoA, true);
        win.showSidebarView(MainWindow::SidebarView::Git);
        GitPanel *gp = win.gitPanel();
        GitClient *gc = gp->client();

        // Prima di init: nessun repo
        bool gotInitialStatus = false;
        auto initConn = connect(gc, &GitClient::statusUpdated, this, [&](const GitStatusSnapshot &) {
            gotInitialStatus = true;
        });
        gc->refreshStatusNow();
        QVERIFY(spinUntil([&] { return gotInitialStatus; }, 4000));
        disconnect(initConn);
        QVERIFY(!gc->lastStatus().isRepo);

        // Init da Lesto
        bool initDone = false;
        auto opConn = connect(gc, &GitClient::operationFinished, this, [&](const QString &, bool opOk, const QString &) {
            if (opOk)
                initDone = true;
        });
        gc->initRepository();
        QVERIFY(spinUntil([&] { return initDone && gc->lastStatus().isRepo && !gc->isWriteBusy(); }, 5000));
        disconnect(opConn);
        runGitSync(repoA, {"config", "user.email", "test@lesto.local"}, &ok);
        runGitSync(repoA, {"config", "user.name", "Lesto Test"}, &ok);
        runGitSync(repoA, {"symbolic-ref", "HEAD", "refs/heads/main"}, &ok);
        runGitSync(repoA, {"remote", "add", "origin", bareDir}, &ok);

        // Primo commit con due file
        writeFile(repoA + "/dfa.c", "int main(void) { return 0; }\n");
        writeFile(repoA + "/note.txt", "riga 1\n");
        gc->refreshStatusNow();
        QVERIFY(spinUntil([&] { return gc->lastStatus().modifiedCount() == 2; }, 5000));
        QVERIFY(win.gitButtonText().contains("2"));

        // Spunta dfa.c e note.txt e fai primo commit locale
        gc->stageFile("dfa.c");
        gc->stageFile("note.txt");
        QVERIFY(spinUntil([&] { return !gc->isWriteBusy() && gc->lastStatus().stagedFiles().size() == 2; }, 5000));
        gp->triggerCommit("Commit iniziale");
        QVERIFY(spinUntil([&] { return !gc->isWriteBusy() && gc->lastStatus().modifiedCount() == 0; }, 5000));

        // Pubblica su origin/main
        bool pushOk = false, gotPush = false;
        connect(gc, &GitClient::pushFinished, this, [&](bool pOk, const QString &) {
            pushOk = pOk;
            gotPush = true;
        });
        gp->triggerPublish(true);
        QVERIFY(spinUntil([&] { return gotPush && !gc->isWriteBusy(); }, 8000));
        QVERIFY(pushOk);

        // 1. Prepara una modifica parziale su dfa.c (staged v1, working tree v2) e una modifica non staged su note.txt
        writeFile(repoA + "/dfa.c", "int main(void) { return 1; } // preparato\n");
        runGitSync(repoA, {"add", "dfa.c"}, &ok);
        QVERIFY(ok);
        writeFile(repoA + "/dfa.c", "int main(void) { return 2; } // ancora da preparare\n");
        writeFile(repoA + "/note.txt", "riga 1\nriga 2 non preparata\n");

        gc->refreshStatusNow();
        QVERIFY(spinUntil([&] { return gc->lastStatus().modifiedCount() == 2; }, 5000));

        // Verifica spunta parziale (Qt::PartiallyChecked) conservata per dfa.c!
        QListWidgetItem *dfaItem = nullptr;
        for (int i = 0; i < gp->fileList()->count(); ++i) {
            if (gp->fileList()->item(i)->text().startsWith("dfa.c"))
                dfaItem = gp->fileList()->item(i);
        }
        QVERIFY(dfaItem != nullptr);
        QCOMPARE(dfaItem->checkState(), Qt::PartiallyChecked);

        // Clic sul file: il diff distingue modifiche preparate nell'indice vs non preparate!
        QString gotStaged, gotUnstaged;
        bool gotDiff = false;
        connect(gc, &GitClient::fileDiffReady, this,
                [&](const QString &rel, const QString &st, const QString &un) {
                    if (rel == "dfa.c") {
                        gotStaged = st;
                        gotUnstaged = un;
                        gotDiff = true;
                    }
                });
        gc->requestFileDiff("dfa.c", false);
        QVERIFY(spinUntil([&] { return gotDiff; }, 5000));
        QVERIFY(gotStaged.contains("return 1"));
        QVERIFY(gotUnstaged.contains("return 2"));
        QVERIFY(win.gitDiffView()->toPlainText().contains("preparate"));
        QVERIFY(win.gitDiffView()->toPlainText().contains("ancora da preparare"));

        // Commit parziale: committa SOLO ciò che è nell'indice (return 1), conservando return 2 e note.txt nel working tree!
        gp->triggerCommit("Commit parziale dfa");
        QVERIFY(spinUntil([&] {
            return !gc->isWriteBusy() && gc->lastStatus().stagedFiles().isEmpty() && gc->lastStatus().ahead == 1;
        }, 6000));
        const QString committedHead = runGitSync(repoA, {"show", "HEAD:dfa.c"}, &ok);
        QVERIFY(committedHead.contains("return 1"));
        QFile wtFile(repoA + "/dfa.c");
        QVERIFY(wtFile.open(QIODevice::ReadOnly));
        QVERIFY(QString::fromUtf8(wtFile.readAll()).contains("return 2"));

        // 2. Simula un push respinto: un altro clone (repoB) pubblica prima su origin/main!
        runGitSync(sandbox.path(), {"clone", bareDir, repoB}, &ok);
        QVERIFY(ok);
        runGitSync(repoB, {"config", "user.email", "other@lesto.local"}, &ok);
        runGitSync(repoB, {"config", "user.name", "Other Dev"}, &ok);
        writeFile(repoB + "/altro.txt", "commit remoto concorrente\n");
        runGitSync(repoB, {"add", "altro.txt"}, &ok);
        runGitSync(repoB, {"commit", "-m", "Commit remoto concorrente"}, &ok);
        runGitSync(repoB, {"push", "origin", "main"}, &ok);
        QVERIFY(ok);

        // Ora repoA prova a pubblicare: il push DEVE essere respinto, il commit locale resta al sicuro
        // e il pulsante diventa "Riprova pubblicazione"! (spec §5, §9)
        gotPush = false;
        pushOk = true;
        gp->triggerPublish(true);
        QVERIFY(spinUntil([&] { return gotPush && !gc->isWriteBusy(); }, 8000));
        QVERIFY(!pushOk);
        QCOMPARE(gp->publishButtonText(), QString("Riprova pubblicazione"));
        // Il commit locale è ancora intatto!
        QVERIFY(runGitSync(repoA, {"log", "-1", "--pretty=%s"}).contains("Commit parziale dfa"));

        // 3. Aggiorna (ff-only) su rami divergenti: conserva lo stato e spiega le opzioni!
        GitClient::UpdateOutcome outcome = GitClient::UpdateOutcome::Error;
        bool gotUpdate = false;
        connect(gc, &GitClient::updateFinished, this, [&](GitClient::UpdateOutcome o, const QString &) {
            outcome = o;
            gotUpdate = true;
        });
        gp->triggerUpdate();
        QVERIFY(spinUntil([&] { return gotUpdate && !gc->isWriteBusy(); }, 8000));
        QCOMPARE(outcome, GitClient::UpdateOutcome::Diverged);
        QVERIFY(gp->feedbackText().contains("divergono"));

        // 4. Gestione rami: crea ramo, cambia ramo, verifica segnalazione file incompatibili su checkout
        gc->createBranch("esperimento");
        QVERIFY(spinUntil([&] { return !gc->isWriteBusy() && gc->lastStatus().branch == "esperimento"; }, 5000));
        // Committiamo la modifica di dfa.c sul ramo esperimento
        gc->stageFile("dfa.c");
        QVERIFY(spinUntil([&] { return !gc->isWriteBusy() && gc->lastStatus().stagedFiles().contains("dfa.c"); }, 5000));
        gp->triggerCommit("Modifica su esperimento");
        QVERIFY(spinUntil([&] { return !gc->isWriteBusy() && gc->lastStatus().stagedFiles().isEmpty(); }, 5000));

        // Ora sporchiamo dfa.c localmente e proviamo a tornare su main (che ha contenuto diverso per dfa.c): conflitto checkout!
        writeFile(repoA + "/dfa.c", "int main(void) { return 999; } // sporco\n");
        QStringList conflictFiles;
        bool gotConflict = false;
        connect(gc, &GitClient::checkoutConflict, this,
                [&](const QString &, const QStringList &files, const QString &) {
                    conflictFiles = files;
                    gotConflict = true;
                });
        gc->checkoutBranch("main");
        QVERIFY(spinUntil([&] { return gotConflict && !gc->isWriteBusy(); }, 5000));
        QVERIFY(conflictFiles.contains("dfa.c"));
        QVERIFY(gp->feedbackText().contains("dfa.c"));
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
    QApplication::setOrganizationName("LestoPhase4Test");
    QApplication::setApplicationName("LestoPhase4Test");
    Phase4Tests t;
    return QTest::qExec(&t, argc, argv);
}

#include "phase4_tests.moc"
