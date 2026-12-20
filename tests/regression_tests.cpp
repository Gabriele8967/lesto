// Test di regressione per i difetti individuati dalla revisione del supervisore.
#include "LatexEditor.h"
#include "MainWindow.h"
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
