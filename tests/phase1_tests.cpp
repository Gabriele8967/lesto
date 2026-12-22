#include "FileExplorer.h"
#include "LanguageProfile.h"
#include "LatexEditor.h"
#include "MainWindow.h"
#include "PdfView.h"
#include "QuickOpenDialog.h"
#include "SearchPanel.h"
#include "SessionManager.h"
#include "ThemeManager.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QSettings>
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
    tick.setInterval(5);
    QObject::connect(&tick, &QTimer::timeout, &loop, [&] {
        if (pred() || t.elapsed() >= timeoutMs)
            loop.quit();
    });
    tick.start();
    loop.exec();
    return pred();
}
} // namespace

class Phase1Tests : public QObject {
    Q_OBJECT
private slots:
    // Verifica: modifica C e Python, rinomina cartella, ripristino sessione senza perdere testo (spec §9 fase 1).
    void multiTabRenameAndSessionRestore()
    {
        QTemporaryDir proj;
        QDir root(proj.path());
        QVERIFY(root.mkpath("src/automi"));
        QVERIFY(root.mkpath("target"));
        {
            QFile f(root.filePath("src/automi/dfa.c"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("#include <stdio.h>\nint main(void) { return 0; }\n");
        }
        {
            QFile f(root.filePath("test.py"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("print('ciao automi')\n");
        }
        {
            QFile f(root.filePath("target/artefatto.o"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("bin");
        }

        MainWindow win;
        win.resize(1280, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        // 1. All'avvio senza progetto: un foglio vuoto, nessuna pagina di benvenuto
        QCOMPARE(win.tabCount(), 1);
        QVERIFY(win.activeTab()->filePath.isEmpty());

        // 2. Apri cartella progetto
        win.openFolder(proj.path(), true);
        QVERIFY(win.sidebarVisible());
        QCOMPARE(SessionManager::recentProjects().first(), QFileInfo(proj.path()).canonicalFilePath());

        // target è escluso di default; "Mostra esclusi" lo rende visibile
        auto treeHasText = [&](const QString &needle) {
            QTreeWidgetItemIterator it(win.fileExplorer()->tree());
            while (*it) {
                if ((*it)->text(0).contains(needle))
                    return true;
                ++it;
            }
            return false;
        };
        QVERIFY(spinUntil([&] { return treeHasText("src/automi"); }, 3000)); // ramo a figlio singolo accorpato (asincrono)!
        QVERIFY(!treeHasText("target"));
        win.fileExplorer()->setShowExcluded(true);
        QVERIFY(spinUntil([&] { return treeHasText("target"); }, 3000));
        win.fileExplorer()->setShowExcluded(false);
        QVERIFY(spinUntil([&] { return !treeHasText("target"); }, 3000));

        // 3. Creazione file con cartelle intermedie tramite '+'
        QString created = win.fileExplorer()->createPath("docs/note/appunti.txt");
        QVERIFY(!created.isEmpty());
        QVERIFY(QFileInfo::exists(created));

        // 4. Scheda di anteprima al singolo clic, promossa a permanente quando si digita
        win.openFile(root.filePath("src/automi/dfa.c"), true, true);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        QCOMPARE(win.activeTab()->languageId, QString("c"));
        QVERIFY(win.activeTab()->isPreview);
        win.editor()->setCursorPosition(1, 0);
        QTest::keyClicks(win.editor(), "// modifica");
        QTest::keyClick(win.editor(), Qt::Key_Return);
        QVERIFY(!win.activeTab()->isPreview); // promossa!
        QVERIFY(win.editor()->isModified());

        // 5. Apri Python accanto al C e verifica Ctrl+Tab MRU
        win.openFile(root.filePath("test.py"), true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        QCOMPARE(win.activeTab()->languageId, QString("python"));
        win.editor()->setCursorPosition(0, 6);
        QTest::keyClicks(win.editor(), "ok_");

        win.switchTabMru(); // torna al C!
        QCOMPARE(win.activeTab()->languageId, QString("c"));
        QVERIFY(win.editor()->text().contains("// modifica"));

        // 6. Rinomina cartella src/automi -> src/dfa mentre dfa.c è aperto e modificato
        QString renamedDir;
        QVERIFY(win.fileExplorer()->renamePath(root.filePath("src/automi"), "dfa", &renamedDir));
        QCOMPARE(win.activeTab()->filePath, QFileInfo(QDir(renamedDir).filePath("dfa.c")).canonicalFilePath());
        QVERIFY(win.editor()->text().contains("// modifica"));

        // Salva entrambe le schede
        win.saveAll();
        QVERIFY(!win.editor()->isModified());
        win.persistSession();

        // 7. Nuova finestra riapre la cartella e ritrova schede, contenuto e linguaggio
        MainWindow win2;
        win2.openFolder(proj.path(), true);
        QVERIFY(spinUntil([&] { return win2.tabCount() >= 2 && win2.fileLoaded(); }, 4000));
        bool foundC = false, foundPy = false;
        for (int i = 0; i < win2.tabCount(); ++i) {
            if (win2.tabAt(i)->filePath.endsWith("/src/dfa/dfa.c"))
                foundC = true;
            if (win2.tabAt(i)->filePath.endsWith("/test.py"))
                foundPy = true;
        }
        QVERIFY(foundC);
        QVERIFY(foundPy);

        QFile checkC(root.filePath("src/dfa/dfa.c"));
        QVERIFY(checkC.open(QIODevice::ReadOnly));
        QVERIFY(QString::fromUtf8(checkC.readAll()).contains("// modifica"));
    }

    void searchAndQuickOpen()
    {
        QTemporaryDir proj;
        QDir root(proj.path());
        QVERIFY(root.mkpath("sub"));
        {
            QFile f(root.filePath("sub/automa.c"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("int stato_iniziale = 42;\n");
        }

        SearchPanel sp;
        sp.setRootPath(proj.path());
        sp.startSearch("stato_iniziale");
        QVERIFY(spinUntil([&] { return !sp.isSearching() && sp.matchCount() >= 1; }, 5000));
        QCOMPARE(sp.matchCount(), 1);

        QuickOpenDialog qo;
        qo.openForProject(proj.path());
        QVERIFY(spinUntil([&] { return qo.isVisible(); }, 1000));
        QTest::qWait(200);
        qo.close();
    }

    void crashDraftRecovery()
    {
        SessionManager::clearAllDrafts();
        RecoveredDraft d;
        d.draftId = "draft-crash-1";
        d.languageId = "python";
        d.content = "x = 12345  # non salvato prima del crash\n";
        d.cursorLine = 0;
        d.cursorCol = 5;
        SessionManager::saveDraft(d);

        MainWindow win;
        win.recoverDraftsIfAny();
        QCOMPARE(win.activeTab()->languageId, QString("python"));
        QVERIFY(win.editor()->text().contains("12345"));
        QVERIFY(win.editor()->isModified());
        SessionManager::clearAllDrafts();
    }

    void smallScreenRuleAndThemeSwitch()
    {
        QTemporaryDir proj;
        QFile tex(proj.path() + "/doc.tex");
        QVERIFY(tex.open(QIODevice::WriteOnly));
        tex.write("\\documentclass{article}\\begin{document}Ciao\\end{document}\n");
        tex.close();

        // Verifica tema Chiaro / Scuro / Segui il sistema + persistenza senza riavvio
        ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
        QVERIFY(ThemeManager::instance().isDarkEffective());
        ThemeManager::instance().loadFromSettings();
        QCOMPARE(ThemeManager::instance().mode(), ThemeManager::Mode::Dark);

        MainWindow win;
        win.resize(920, 700); // con barra laterale da 250px, 920-250=670 < 880 (2*440) -> richiude barra laterale!
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        // Pagina PDF bianca per impostazione predefinita anche in tema scuro, invertibile su richiesta
        QVERIFY(!win.pdfView()->invertPages());
        win.pdfView()->setInvertPages(true);
        QVERIFY(win.pdfView()->invertPages());
        win.pdfView()->setInvertPages(false);

        win.openFolder(proj.path(), true);
        win.setSidebarVisible(true);
        win.openFile(proj.path() + "/doc.tex", true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        // Regola schermi piccoli: barra laterale richiusa automaticamente!
        QVERIFY(!win.sidebarVisible());

        // Cambio tema istantaneo Scuro -> Chiaro
        ThemeManager::instance().setMode(ThemeManager::Mode::Light);
        QVERIFY(!ThemeManager::instance().isDarkEffective());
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
    QApplication::setOrganizationName("LestoPhase1Test");
    QApplication::setApplicationName("LestoPhase1Test");
    Phase1Tests t;
    return QTest::qExec(&t, argc, argv);
}

#include "phase1_tests.moc"
