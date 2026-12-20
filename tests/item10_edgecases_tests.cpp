// Verifica completa (Voce 10) dei casi limite della specifica Lesto.md §1-§9:
// - rinomina cartella con file aperti e modificati;
// - trascinamento (movePath + banner di destinazione dragMove);
// - file cambiato sul disco mentre è in modifica (banner + DiffView);
// - progetto non attendibile (modalità sola modifica, compilazione disabilitata);
// - profilo Ruby JSON esattamente come nell'esempio §3;
// - capitolo incluso da due documenti principali (scelta e persistenza);
// - SyncTeX bidirezionale (Ctrl+clic editor -> PDF e PDF -> editor);
// - Git: commit parziale preparato da fuori, push respinto -> "Riprova pubblicazione",
//   rami divergenti con spiegazione, cambio ramo con elenco file in conflitto;
// - regola dei 440 px sugli schermi piccoli (chiusura barra laterale, F6, Ctrl+\);
// - acquisizione schermate reali su DISPLAY=:99 (quando LESTO_SHOT_DIR è impostata).

#include "BottomPanel.h"
#include "DiffView.h"
#include "FileExplorer.h"
#include "GitClient.h"
#include "GitPanel.h"
#include "LanguageProfile.h"
#include "LatexEditor.h"
#include "LatexProject.h"
#include "MainWindow.h"
#include "PdfView.h"
#include "PreviewController.h"
#include "RunController.h"
#include "SyncTex.h"
#include "ThemeManager.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>

#include <functional>

namespace {

bool spinUntil(const std::function<bool()> &pred, int timeoutMs)
{
    if (pred())
        return true;
    QElapsedTimer t;
    t.start();
    QEventLoop loop;
    QTimer tick;
    tick.setInterval(15);
    QObject::connect(&tick, &QTimer::timeout, &loop, [&] {
        if (pred() || t.elapsed() >= timeoutMs)
            loop.quit();
    });
    tick.start();
    loop.exec();
    return pred();
}

void writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
    QCOMPARE(f.write(data), qint64(data.size()));
    f.close();
}

void saveShot(QWidget *w, const QString &name)
{
    const QString dir = qEnvironmentVariable("LESTO_SHOT_DIR");
    if (dir.isEmpty() || !w)
        return;
    QDir().mkpath(dir);
    QTest::qWait(150);
    w->grab().save(dir + '/' + name + ".png");
}

void runGitSync(const QString &cwd, const QStringList &args)
{
    QProcess p;
    p.setWorkingDirectory(cwd);
    p.start(QStringLiteral("git"), args);
    QVERIFY2(p.waitForFinished(15000) && p.exitCode() == 0,
             qPrintable(QString("git %1 failed: %2").arg(args.join(' '), QString::fromUtf8(p.readAllStandardError()))));
}

QString repoTmpBase()
{
    QString b = QDir::cleanPath(QDir::currentPath() + "/.dev/tmp");
    if (!QFileInfo::exists(QDir::currentPath() + "/CMakeLists.txt"))
        b = QDir::cleanPath(QDir::currentPath() + "/../.dev/tmp");
    QDir().mkpath(b);
    return b;
}

} // namespace

class Item10EdgeCasesTests : public QObject {
    Q_OBJECT

private slots:
    // 1. Rinomina di cartella con file aperti e modificati + Trascinamento file
    void folderRenameWithOpenFileAndDragMove()
    {
        QTemporaryDir proj;
        const QString origFile = proj.path() + "/src/automi/dfa.c";
        writeFile(origFile, "int main(void) { return 0; }\n");
        QDir().mkpath(proj.path() + "/dest");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        win.openFile(origFile, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded() && win.activeTab() && win.activeTab()->filePath == QFileInfo(origFile).canonicalFilePath(); }, 4000));

        // Modifica il file in memoria senza salvare
        win.editor()->setText("int main(void) { return 42; }\n");
        QVERIFY(win.editor()->isModified());

        // Rinomina la cartella "automi" -> "macchine"
        QString newDir;
        QString err;
        QVERIFY2(win.fileExplorer()->renamePath(proj.path() + "/src/automi", "macchine", &newDir, &err), qPrintable(err));
        const QString expectedFile = QFileInfo(proj.path() + "/src/macchine/dfa.c").canonicalFilePath();
        QCOMPARE(win.activeTab()->filePath, expectedFile);
        QVERIFY(win.editor()->text().contains("return 42;"));
        QVERIFY(win.editor()->isModified());

        // Trascinamento / spostamento file in dest/ + verifica banner di destinazione drag
        emit win.fileExplorer()->tree()->dragDestinationChanged(proj.path() + "/dest");
        QTest::qWait(50);
        bool sawDropHint = false;
        for (QLabel *l : win.fileExplorer()->findChildren<QLabel *>()) {
            if (l->isVisible() && l->text().contains("dest"))
                sawDropHint = true;
        }
        QVERIFY2(sawDropHint, "Il banner di destinazione durante il trascinamento non è apparso");
        emit win.fileExplorer()->tree()->dragDestinationChanged({});

        QString movedPath;
        QVERIFY2(win.fileExplorer()->movePath(expectedFile, proj.path() + "/dest", &movedPath, &err), qPrintable(err));
        QCOMPARE(win.activeTab()->filePath, QFileInfo(proj.path() + "/dest/dfa.c").canonicalFilePath());
        QVERIFY(win.editor()->text().contains("return 42;"));
    }

    // 2. File cambiato sul disco mentre è in modifica (banner + confronto diff)
    void externalDiskModificationWhileDirty()
    {
        ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
        QTemporaryDir proj;
        const QString file = proj.path() + "/note.c";
        writeFile(file, "int a = 1;\nint b = 2;\n");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFile(file, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("int a = 1;"); }, 3000));

        // Modifica nell'editor (dirty)
        win.editor()->setText("int a = 100;\nint b = 2;\n");
        QVERIFY(win.editor()->isModified());

        // Modifica esterna su disco
        QTest::qWait(150);
        writeFile(file, "int a = 1;\nint b = 999;\n");

        // Deve comparire il banner di conflitto esterno senza sovrascrivere il buffer
        bool bannerVisible = spinUntil([&] {
            for (QLabel *l : win.findChildren<QLabel *>()) {
                if (l->isVisible() && l->text().contains("cambiato sul disco"))
                    return true;
            }
            return false;
        }, 4000);
        QVERIFY2(bannerVisible, "Banner file cambiato sul disco non mostrato");
        QVERIFY(win.editor()->text().contains("int a = 100;"));
        saveShot(&win, "item10_external_change");

        // Verifica DiffView sul confronto disco vs bozza
        DiffView dv;
        dv.setTextComparison("Versione su disco", "int a = 1;\nint b = 999;\n",
                             "Tua bozza nell'editor", "int a = 100;\nint b = 2;\n");
        QVERIFY(dv.toPlainText().contains("-int b = 999;"));
        QVERIFY(dv.toPlainText().contains("+int a = 100;"));
    }

    // 3. Progetto non attendibile (sola modifica, compilazione automatica bloccata)
    void untrustedProjectEditOnlyMode()
    {
        ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
        QTemporaryDir proj;
        const QString tex = proj.path() + "/doc.tex";
        writeFile(tex, "\\documentclass{article}\\begin{document}Ciao\\end{document}\n");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        // Apre SENZA trust!
        win.openFolder(proj.path(), false);
        win.openFile(tex, false, false);
        QTest::qWait(300);

        QVERIFY(!win.preview()->isEnabled());
        bool trustBarVisible = false;
        for (QLabel *l : win.findChildren<QLabel *>()) {
            if (l->isVisible() && l->text().contains("sola modifica", Qt::CaseInsensitive))
                trustBarVisible = true;
        }
        QVERIFY2(trustBarVisible, "Banner progetto non attendibile non visibile");
        saveShot(&win, "item10_untrusted");
    }

    // 4. Profilo Ruby JSON esatto dall'esempio della specifica §3
    void rubyJsonProfileFromSpecExample()
    {
        const QString dir = LanguageRegistry::instance().userProfilesDir();
        QDir().mkpath(dir);
        const QString jsonPath = QDir(dir).filePath("ruby.json");
        const QByteArray specJson = R"({
  "id": "ruby",
  "label": "Ruby",
  "extensions": [".rb"],
  "highlight": "ruby",
  "run": [{"program": "ruby", "args": ["{file}"], "cwd": "{fileDir}"}],
  "languageServer": {"program": "ruby-lsp", "args": []}
})";
        writeFile(jsonPath, specJson);
        LanguageRegistry::instance().reloadUserProfiles();

        const LanguageProfile *p = LanguageRegistry::instance().findById("ruby");
        QVERIFY(p != nullptr);
        QCOMPARE(p->label, QString("Ruby"));
        QVERIFY(p->extensions.contains(".rb"));
        QCOMPARE(p->highlight, QString("ruby"));
        QCOMPARE(p->languageServer.program, QString("ruby-lsp"));
        QCOMPARE(p->runSteps.size(), 1);
        QCOMPARE(p->runSteps.first().program, QString("ruby"));
        QCOMPARE(p->runSteps.first().args, QStringList{"{file}"});
        QCOMPARE(p->runSteps.first().cwd, QString("{fileDir}"));

        // Verifica sostituzione variabili in argomenti singoli (anche con spazi nel nome!)
        QHash<QString, QString> vars{
            {"file", "/tmp/mio progetto/saluta.rb"},
            {"fileDir", "/tmp/mio progetto"},
        };
        const QStringList subArgs = LanguageRegistry::substituteArgs(p->runSteps.first().args, vars);
        QCOMPARE(subArgs, QStringList{"/tmp/mio progetto/saluta.rb"});
    }

    // 5. Capitolo incluso da due documenti principali + SyncTeX bidirezionale (Ctrl+clic)
    void chapterIncludedByTwoRootsAndBidirectionalSyncTex()
    {
        QTemporaryDir proj;
        const QString tesi = proj.path() + "/tesi.tex";
        const QString disp = proj.path() + "/dispensa.tex";
        const QString cap = proj.path() + "/cap_comune.tex";
        writeFile(tesi,
                  "\\documentclass{article}\n"
                  "\\begin{document}\n"
                  "\\section{Tesi}\n"
                  "\\input{cap_comune}\n"
                  "\\end{document}\n");
        writeFile(disp,
                  "\\documentclass{article}\n"
                  "\\begin{document}\n"
                  "\\section{Dispensa}\n"
                  "\\input{cap_comune}\n"
                  "\\end{document}\n");
        writeFile(cap,
                  "\\section{Capitolo condiviso}\n"
                  "Equazione di prova: $E = mc^2$.\n");

        // Rileva ambiguità: due documenti principali includono cap_comune.tex!
        const auto res = LatexProject::resolveMainDocument(proj.path(), cap);
        QVERIFY(res.needsUserChoice);
        QCOMPARE(res.candidateRoots.size(), 2);
        QVERIFY(res.candidateRoots.contains("tesi.tex"));
        QVERIFY(res.candidateRoots.contains("dispensa.tex"));

        // Con scelta ricordata risolve senza chiedere di nuovo
        const auto resRemembered = LatexProject::resolveMainDocument(proj.path(), cap, "dispensa.tex");
        QVERIFY(!resRemembered.needsUserChoice);
        QCOMPARE(resRemembered.mainRelPath, QString("dispensa.tex"));

        // Verifica SyncTeX bidirezionale reale su tesi.tex + cap_comune.tex
        if (QStandardPaths::findExecutable("pdflatex").isEmpty() ||
            QStandardPaths::findExecutable("synctex").isEmpty())
            QSKIP("pdflatex o synctex non installati");

        ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
        MainWindow win;
        win.resize(1360, 860);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        win.openFile(tesi, true, false);
        QVERIFY(spinUntil([&] {
            return win.pdfView()->hasDocument() && win.preview()->state() == PreviewController::State::Idle &&
                   !win.lastResult().synctexPath.isEmpty();
        }, 20000));

        // Forward SyncTeX: cap_comune.tex riga 2 -> PDF (pagina 1)
        SyncTexRunner sync;
        SyncTexForwardResult fwd;
        bool fwdDone = false;
        connect(&sync, &SyncTexRunner::forwardReady, this, [&](const SyncTexForwardResult &r) {
            fwd = r;
            fwdDone = true;
        });
        sync.forwardSearch(proj.path(), win.preview()->mirrorSrcDir(), win.lastResult().pdfPath, cap, 2, 0);
        QVERIFY2(spinUntil([&] { return fwdDone; }, 8000) && fwd.ok, qPrintable(fwd.error));
        QCOMPARE(fwd.page1Based, 1);

        // Inverse SyncTeX: PDF (pagina 1, punto trovato) -> sorgente (cap_comune.tex, riga ~2)
        SyncTexInverseResult inv;
        bool invDone = false;
        connect(&sync, &SyncTexRunner::inverseReady, this, [&](const SyncTexInverseResult &r) {
            inv = r;
            invDone = true;
        });
        const QPointF pt = fwd.pdfPointRect.center();
        sync.inverseSearch(proj.path(), win.preview()->mirrorSrcDir(), win.lastResult().pdfPath, fwd.page1Based, pt.x(), pt.y());
        QVERIFY2(spinUntil([&] { return invDone; }, 8000) && inv.ok, qPrintable(inv.error));
        QVERIFY2(QFileInfo(inv.absSourcePath).fileName() == "cap_comune.tex", qPrintable(inv.absSourcePath));
        QVERIFY2(inv.line1Based >= 1 && inv.line1Based <= 3, qPrintable(QString::number(inv.line1Based)));

        // Testa anche inversione colore pagina PDF in modalità scura + screenshot
        win.pdfView()->setInvertPages(true);
        QVERIFY(win.pdfView()->invertPages());
        saveShot(&win, "item10_pdf_inverted");
        win.pdfView()->setInvertPages(false);
    }

    // 6. Git: commit parziale esterno, push respinto -> "Riprova pubblicazione", rami divergenti, conflitto cambio ramo
    void gitPartialExternalCommitRejectedPushDivergedAndBranchConflict()
    {
        ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
        const QString tmpBase = repoTmpBase();
        qputenv("GIT_CEILING_DIRECTORIES", tmpBase.toUtf8());
        QTemporaryDir root(tmpBase + "/item10-git-XXXXXX");
        QVERIFY(root.isValid());

        const QString bare = root.path() + "/remote.git";
        const QString local = root.path() + "/local";
        const QString other = root.path() + "/other";
        QDir().mkpath(bare);
        QDir().mkpath(local);
        runGitSync(bare, {"init", "--bare", "-q", "-b", "main"});
        runGitSync(local, {"init", "-q", "-b", "main"});
        runGitSync(local, {"config", "user.email", "test@lesto.local"});
        runGitSync(local, {"config", "user.name", "Lesto"});
        writeFile(local + "/a.txt", "riga1\nriga2\n");
        runGitSync(local, {"add", "a.txt"});
        runGitSync(local, {"commit", "-q", "-m", "iniziale"});
        runGitSync(local, {"remote", "add", "origin", bare});
        runGitSync(local, {"push", "-q", "-u", "origin", "main"});

        // Clone secondario che crea un commit remoto in avanti (per push respinto e rami divergenti)
        runGitSync(root.path(), {"clone", "-q", bare, other});
        runGitSync(other, {"config", "user.email", "other@lesto.local"});
        runGitSync(other, {"config", "user.name", "Altro"});
        writeFile(other + "/remoto.txt", "da remoto\n");
        runGitSync(other, {"add", "remoto.txt"});
        runGitSync(other, {"commit", "-q", "-m", "commit remoto"});
        runGitSync(other, {"push", "-q", "origin", "main"});

        // a) Commit parziale preparato da fuori: prepara "riga_indice" in index, poi aggiungi "riga_worktree" su disco
        writeFile(local + "/a.txt", "riga1\nriga_indice\n");
        runGitSync(local, {"add", "a.txt"});
        writeFile(local + "/a.txt", "riga1\nriga_indice\nriga_worktree\n");

        GitPanel panel;
        panel.resize(420, 680);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.setProjectDir(local);
        GitClient &gc = *panel.client();

        QVERIFY(spinUntil([&] { return gc.lastStatus().isRepo && gc.lastStatus().files.size() == 1; }, 5000));
        QCOMPARE(gc.lastStatus().files.first().checkState(), Qt::PartiallyChecked);

        // Diff distingue indice vs worktree
        QString gotStaged, gotUnstaged;
        bool diffOk = false;
        connect(&gc, &GitClient::fileDiffReady, this, [&](const QString &, const QString &s, const QString &u) {
            gotStaged = s;
            gotUnstaged = u;
            diffOk = true;
        });
        gc.requestFileDiff("a.txt", false);
        QVERIFY(spinUntil([&] { return diffOk; }, 5000));
        QVERIFY(gotStaged.contains("+riga_indice"));
        QVERIFY(gotUnstaged.contains("+riga_worktree"));

        // Commit locale committa SOLO ciò che è nell'indice, preservando riga_worktree!
        bool committed = false;
        connect(&gc, &GitClient::operationFinished, this, [&](const QString &op, bool ok, const QString &) {
            if (op.contains("Commit", Qt::CaseInsensitive) && ok) committed = true;
        });
        gc.commitStaged("commit parziale");
        QVERIFY(spinUntil([&] { return committed; }, 5000));
        // Dopo il commit, a.txt ha ancora la modifica unstaged riga_worktree!
        QVERIFY(spinUntil([&] {
            return gc.lastStatus().files.size() == 1 &&
                   !gc.lastStatus().files.first().hasStaged() &&
                   gc.lastStatus().files.first().hasUnstaged();
        }, 5000));

        // b) Push respinto: commit locale resta integro, pulsante diventa "Riprova pubblicazione"!
        bool pushDone = false, pushOk = true;
        connect(&gc, &GitClient::pushFinished, this, [&](bool ok, const QString &) {
            pushOk = ok;
            pushDone = true;
        });
        gc.pushExplicit("origin", "main");
        QVERIFY(spinUntil([&] { return pushDone; }, 8000));
        QVERIFY(!pushOk);
        QTest::qWait(100);
        bool hasRetryBtn = false;
        for (QPushButton *b : panel.findChildren<QPushButton *>()) {
            if (b->text().contains("Riprova pubblicazione"))
                hasRetryBtn = true;
        }
        QVERIFY2(hasRetryBtn, "Dopo push respinto il pulsante non è diventato 'Riprova pubblicazione'");
        saveShot(&panel, "item10_git_partial_and_retry");

        // c) Aggiorna con rami divergenti: conserva stato e spiega le opzioni in italiano!
        GitClient::UpdateOutcome outcome = GitClient::UpdateOutcome::UpToDate;
        QString updMsg;
        bool updDone = false;
        connect(&gc, &GitClient::updateFinished, this, [&](GitClient::UpdateOutcome o, const QString &m) {
            outcome = o;
            updMsg = m;
            updDone = true;
        });
        gc.updateFastForward();
        QVERIFY(spinUntil([&] { return updDone; }, 8000));
        QCOMPARE(outcome, GitClient::UpdateOutcome::Diverged);
        QVERIFY2(updMsg.contains("diverg", Qt::CaseInsensitive), qPrintable(updMsg));

        // d) Cambio ramo con conflitti: segnala esattamente il file in conflitto!
        runGitSync(local, {"branch", "altro_ramo", "HEAD~1"});
        QStringList conflictFiles;
        bool conflictSeen = false;
        connect(&gc, &GitClient::checkoutConflict, this,
                [&](const QString &, const QStringList &files, const QString &) {
                    conflictFiles = files;
                    conflictSeen = true;
                });
        gc.checkoutBranch("altro_ramo");
        QVERIFY(spinUntil([&] { return conflictSeen; }, 8000));
        QVERIFY2(conflictFiles.contains("a.txt"), qPrintable(conflictFiles.join(", ")));
    }

    // 7. Regola dei 440 px sugli schermi piccoli + BottomPanel con comando lungo (Ferma/Pulisci visibili!)
    void smallScreen440PxRuleAndBottomPanelLongCommand()
    {
        ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
        QTemporaryDir proj;
        const QString tex = proj.path() + "/piccolo.tex";
        writeFile(tex, "\\documentclass{article}\\begin{document}Prova 440px.\\end{document}\n");

        MainWindow win;
        win.resize(1300, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        win.openFile(tex, true, false);
        QVERIFY(spinUntil([&] { return win.pdfView()->hasDocument(); }, 15000));

        // Apri esplicitamente la barra laterale con split attivo su finestra ampia
        win.setSidebarVisible(true);
        QTest::qWait(100);
        QVERIFY(win.sidebarVisible());

        // Riduci la finestra a 860 px: con barra laterale (~240 px) restano ~620 px (< 2*440=880 px)
        // -> la barra laterale DEVE richiudersi automaticamente, mantenendo lo split attivo!
        win.resize(860, 680);
        QTest::qWait(150);
        QVERIFY2(!win.sidebarVisible(), "La barra laterale non si è richiusa sotto i 440 px per metà");
        QVERIFY(win.pdfView()->isVisible());
        saveShot(&win, "item10_440px_split");

        // F6 alterna vista singola sorgente / PDF; Ctrl+\ ripristina le due metà
        win.resize(1200, 800);
        win.activateWindow();
        win.editor()->setFocus();
        QTest::qWait(100);
        QTest::keyClick(win.editor(), Qt::Key_F6);
        QTest::qWait(100);
        QVERIFY(!win.pdfView()->isVisible()); // ora solo sorgente
        QTest::keyClick(win.editor(), Qt::Key_F6);
        QTest::qWait(100);
        QVERIFY(win.pdfView()->isVisible());  // ora solo PDF
        QTest::keyClick(win.pdfView(), Qt::Key_Backslash, Qt::ControlModifier);
        QTest::qWait(100);
        QVERIFY(win.pdfView()->isVisible());  // split ripristinato!
        QVERIFY(win.editor()->isVisible());

        // Verifica che un comando lunghissimo nel BottomPanel non spinga via i pulsanti Ferma / Pulisci / ×
        win.setBottomPanelVisible(true);
        win.bottomPanel()->showView(BottomPanel::View::Run);
        win.bottomPanel()->setRunState(
            true,
            "/usr/bin/cc -std=c17 -Wall -Wextra /percorso/molto/lungo/ripetuto/ripetuto/ripetuto/ripetuto/sorgente.c -o /percorso/molto/lungo/uscita",
            "In esecuzione…");
        QTest::qWait(100);
        QToolButton *stopBtn = nullptr;
        for (QToolButton *b : win.bottomPanel()->findChildren<QToolButton *>()) {
            if (b->text().contains("Ferma"))
                stopBtn = b;
        }
        QVERIFY(stopBtn != nullptr);
        QVERIFY(stopBtn->isVisible());
        QVERIFY2(stopBtn->geometry().right() <= win.bottomPanel()->width(),
                 qPrintable(QString("stopBtn right=%1 > panel width=%2")
                                .arg(stopBtn->geometry().right())
                                .arg(win.bottomPanel()->width())));
        saveShot(&win, "item10_bottom_long_cmd");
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
    QApplication::setOrganizationName("LestoItem10Test");
    QApplication::setApplicationName("LestoItem10Test");
    Item10EdgeCasesTests t;
    return QTest::qExec(&t, argc, argv);
}

#include "item10_edgecases_tests.moc"
