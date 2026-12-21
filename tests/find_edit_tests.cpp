#include "BottomPanel.h"
#include "FindReplaceBar.h"
#include "LatexEditor.h"
#include "MainWindow.h"
#include "TerminalWidget.h"
#include "ThemeManager.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QtTest/QtTest>

#include <functional>

namespace {

bool spinUntil(const std::function<bool()> &pred, int timeoutMs = 8000)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        if (pred())
            return true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QTest::qWait(10);
    }
    return pred();
}

void showAndActivate(QWidget &win)
{
    win.show();
    QVERIFY(QTest::qWaitForWindowExposed(&win));
    win.raise();
    win.activateWindow();
    (void)QTest::qWaitForWindowActive(&win, 1000);
    QCoreApplication::processEvents();
}

void writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(f.write(data), qint64(data.size()));
    f.close();
}

QMenu *findMenuByTitle(QMenuBar *bar, const QString &cleanTitle)
{
    for (QAction *a : bar->actions()) {
        if (QMenu *m = a->menu()) {
            QString t = m->title();
            t.remove('&');
            if (t == cleanTitle)
                return m;
        }
    }
    return nullptr;
}

QAction *findActionByPrefix(QMenu *menu, const QString &prefix)
{
    if (!menu)
        return nullptr;
    for (QAction *a : menu->actions()) {
        if (!a->isSeparator() && a->text().startsWith(prefix))
            return a;
    }
    return nullptr;
}

} // namespace

class FindEditTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("LestoTestFindEdit"));
        QCoreApplication::setApplicationName(QStringLiteral("LestoTestFindEdit"));
        ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
    }

    // 1. Creazione lazy + barra Trova non modale + selezione iniziale + opzioni + F3/Shift+F3 + Esc + Ctrl+Z (f1.sh)
    void lazyFindBarSelectionOptionsNavigationAndF1Flow()
    {
        QTemporaryDir proj;
        const QString pyFile = proj.path() + "/prova.py";
        writeFile(pyFile,
                  "def saluta():\n"
                  "    print('ciao mondo')\n"
                  "    print('CIAO a tutti')\n"
                  "    print('ciaone non intera')\n"
                  "    print('ciao finale')\n");

        MainWindow win;
        win.resize(1200, 760);
        showAndActivate(win);

        // Creazione lazy: la barra NON esiste prima di Ctrl+F!
        QVERIFY2(win.findReplaceBar() == nullptr, "FindReplaceBar deve essere creata solo al primo utilizzo!");

        win.openFolder(proj.path(), true);
        win.openFile(pyFile, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        QVERIFY(win.findReplaceBar() == nullptr);

        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        ed->setFocus();
        QCoreApplication::processEvents();

        // Seleziona "ciao" e premi Ctrl+F: il testo selezionato deve diventare la query
        ed->setSelection(1, 11, 1, 15);
        QCOMPARE(ed->selectedText(), QStringLiteral("ciao"));
        QTest::keyClick(ed, Qt::Key_F, Qt::ControlModifier);
        QCoreApplication::processEvents();

        FindReplaceBar *bar = win.findReplaceBar();
        QVERIFY(bar != nullptr);
        QVERIFY(bar->isVisible());
        QVERIFY(!bar->isReplaceMode());
        QCOMPARE(bar->findInput()->text(), QStringLiteral("ciao"));
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(bar->findInput()));

        // Attende completamento ricerca asincrona: case-insensitive deve trovare 4 occorrenze
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 4; }, 3000));
        QCOMPARE(bar->countLabel()->text(), QStringLiteral("1 di 4"));
        QVERIFY2(ed->hasFindHighlights() && ed->findHighlightCountForTest() >= 4,
                 "Tutte le occorrenze visibili devono essere evidenziate!");

        // F3 / Shift+F3 ciclici
        QTest::keyClick(bar->findInput(), Qt::Key_F3);
        QCoreApplication::processEvents();
        QCOMPARE(bar->countLabel()->text(), QStringLiteral("2 di 4"));
        QTest::keyClick(bar->findInput(), Qt::Key_F3, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QCOMPARE(bar->countLabel()->text(), QStringLiteral("1 di 4"));
        QTest::keyClick(bar->findInput(), Qt::Key_F3, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QCOMPARE(bar->countLabel()->text(), QStringLiteral("4 di 4"));

        // Maiuscole/minuscole (Aa): "ciao" deve trovarne 3 (esclude "CIAO")
        bar->caseButton()->click();
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 3; }, 3000));

        // Parola intera (\b): esclude anche "ciaone" -> 2 occorrenze
        bar->wordButton()->click();
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 2; }, 3000));

        // Regex (.*): cerca "print\('[^']+'\)"
        bar->caseButton()->click();
        bar->wordButton()->click();
        bar->regexButton()->click();
        bar->findInput()->setText(QStringLiteral("print\\('[^']+'\\)"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 4; }, 3000));

        // Cambio tema chiaro/scuro a barra aperta senza errori
        ThemeManager::instance().setMode(ThemeManager::Mode::Light);
        QCoreApplication::processEvents();
        ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
        QCoreApplication::processEvents();

        // Flusso esatto f1.sh: Esc chiude barra, pulisce highlight, riporta focus; scrive ABC e Ctrl+Z annulla
        QTest::keyClick(bar->findInput(), Qt::Key_Escape);
        QCoreApplication::processEvents();
        QVERIFY(!bar->isVisible());
        QVERIFY(!ed->hasFindHighlights());
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(ed));

        const QString beforeEdit = ed->text();
        ed->setCursorPosition(ed->lines() - 1, ed->lineLength(ed->lines() - 1));
        QTest::keyClicks(ed, "ABC");
        QVERIFY(ed->text().endsWith(QStringLiteral("ABC")));
        QTest::keyClick(ed, Qt::Key_Escape);
        QTest::keyClick(ed, Qt::Key_Z, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(ed->text(), beforeEdit);
    }

    // 2. Sostituisci e Sostituisci tutto (anche regex con gruppi $1) in UN SOLO passo di annullamento + sola lettura
    void replaceOneReplaceAllSingleUndoAndReadOnly()
    {
        MainWindow win;
        win.resize(1100, 700);
        showAndActivate(win);

        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        const QString original = QStringLiteral("var_1 = 10\nvar_2 = 20\nvar_3 = 30\nvar_4 = 40\n");
        ed->setText(original);
        ed->setFocus();
        QCoreApplication::processEvents();

        // Ctrl+H apre in modalità Sostituisci
        QTest::keyClick(ed, Qt::Key_H, Qt::ControlModifier);
        QCoreApplication::processEvents();
        FindReplaceBar *bar = win.findReplaceBar();
        QVERIFY(bar && bar->isVisible() && bar->isReplaceMode());

        // Sostituisci una sola occorrenza letterale
        bar->findInput()->setText(QStringLiteral("var_"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 4; }, 3000));
        bar->replaceInput()->setText(QStringLiteral("num_"));
        bar->replaceButton()->click();
        QCoreApplication::processEvents();
        QVERIFY(ed->text().contains(QStringLiteral("num_1 = 10")));
        QCOMPARE(ed->text().count(QStringLiteral("var_")), 3);
        ed->undo();
        QCOMPARE(ed->text(), original);

        // Sostituisci tutto con regex + backreference $1: UN SOLO Ctrl+Z deve ripristinare tutto!
        bar->regexButton()->click();
        bar->findInput()->setText(QStringLiteral("var_([0-9]+)"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 4; }, 3000));
        bar->replaceInput()->setText(QStringLiteral("item_$1"));
        bar->replaceAllButton()->click();
        QVERIFY(spinUntil([&] { return !bar->isReplaceRunning() && ed->text().startsWith(QStringLiteral("item_1")); }, 3000));
        QCOMPARE(ed->text(), QStringLiteral("item_1 = 10\nitem_2 = 20\nitem_3 = 30\nitem_4 = 40\n"));

        // Un solo passo di annullamento!
        ed->setFocus();
        QTest::keyClick(ed, Qt::Key_Z, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(ed->text(), original);

        // File in sola lettura: niente sostituzione!
        ed->setReadOnly(true);
        bar->openForEditor(ed, true);
        bar->findInput()->setText(QStringLiteral("var_1"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 1; }, 3000));
        QVERIFY(!bar->replaceInput()->isEnabled());
        QVERIFY(!bar->replaceButton()->isEnabled());
        QVERIFY(!bar->replaceAllButton()->isEnabled());
        QVERIFY(!bar->replaceOne());
        QCOMPARE(bar->replaceAll(), 0);
        QCOMPARE(ed->text(), original);
    }

    // 3. File 10 MB (primo risultato veloce + GUI non bloccata) e regex patologiche fermate senza freeze
    void largeFile10MBAndPathologicalRegexSafe()
    {
        MainWindow win;
        win.resize(1100, 700);
        showAndActivate(win);

        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);

        // Genera un buffer di 10 MB con un'occorrenza vicino al fondo
        QByteArray chunk("riga di codice di prova numero 0123456789 abcdefghijklmnopqrstuvwxyz\n");
        QByteArray big;
        big.reserve(10 * 1024 * 1024 + 256);
        while (big.size() < 10 * 1024 * 1024)
            big.append(chunk);
        big.append("AGO_NEL_PAGLIAIO_10MB_TROVATO\n");
        ed->setText(QString::fromUtf8(big));
        ed->setCursorPosition(0, 0);
        ed->setFocus();
        QCoreApplication::processEvents();

        QTest::keyClick(ed, Qt::Key_F, Qt::ControlModifier);
        QCoreApplication::processEvents();
        FindReplaceBar *bar = win.findReplaceBar();
        QVERIFY(bar && bar->isVisible());

        QSignalSpy firstSpy(bar, &FindReplaceBar::firstMatchLocated);
        QElapsedTimer timer;
        timer.start();
        bar->findInput()->setText(QStringLiteral("AGO_NEL_PAGLIAIO_10MB_TROVATO"));
        QVERIFY(spinUntil([&] { return firstSpy.count() >= 1; }, 2000));
        const qint64 firstMs = timer.elapsed();
        QVERIFY2(firstMs < 150, qPrintable(QStringLiteral("Primo risultato su 10 MB troppo lento: %1 ms").arg(firstMs)));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 1; }, 3000));

        // Regex patologica (a+)+b su una riga con 80 'a' + '!b' (la 'b' finale impedisce lo scarto rapido
        // del prefisso e forza backtracking esponenziale 2^80, fermato da PCRE2 match_limit senza freeze!)
        ed->setText(QString(80, QLatin1Char('a')) + QStringLiteral("!b\n"));
        ed->setCursorPosition(0, 0);
        bar->regexButton()->setChecked(true);

        QSignalSpy doneSpy(bar, &FindReplaceBar::searchFinished);
        QElapsedTimer rxTimer;
        rxTimer.start();
        bar->findInput()->setText(QStringLiteral("(a+)+c"));
        // Testa prima con 'c' presente dopo '!' così il motore entra davvero nel backtracking esponenziale
        ed->setText(QString(80, QLatin1Char('a')) + QStringLiteral("!c\n"));
        doneSpy.clear();
        rxTimer.restart();
        bar->findInput()->setText(QStringLiteral("(a+)+b"));
        // Sostituisce con pattern che fa backtracking reale su "...!b": "(a+)+x" con 'x' assente è scartato O(n),
        // mentre "(a+)+b" su "aaaa...!b" no; se PCRE2 ottimizza comunque "(a+)+b", usiamo "(a|aa)+b" su "aaaa...!b"
        // (ambiguità di alternanza che costringe backtracking esponenziale reale!)
        ed->setText(QString(60, QLatin1Char('a')) + QStringLiteral("!b\n"));
        doneSpy.clear();
        rxTimer.restart();
        bar->findInput()->setText(QStringLiteral("(a|aa)+b"));
        QVERIFY(spinUntil([&] { return doneSpy.count() >= 1; }, 2000));
        QVERIFY2(rxTimer.elapsed() < 500,
                 qPrintable(QStringLiteral("Regex patologica ha impiegato troppo: %1 ms").arg(rxTimer.elapsed())));
        QVERIFY2(bar->lastHadComplexityLimit(), "La regex patologica deve segnalare il limite di complessità!");
        QVERIFY(bar->countLabel()->text().contains(QStringLiteral("complessa"), Qt::CaseInsensitive));

        // Regex invalida -> errore pulito, nessun crash
        doneSpy.clear();
        bar->findInput()->setText(QStringLiteral("[non_chiusa"));
        QVERIFY(spinUntil([&] { return doneSpy.count() >= 1; }, 2000));
        QVERIFY(bar->lastHadInvalidRegex());
        QVERIFY(bar->countLabel()->text().contains(QStringLiteral("non valida"), Qt::CaseInsensitive));
    }

    // 4. Vai alla riga (Ctrl+G), menu Modifica completo (stato abilitato + Ctrl+P/Ctrl+L in colonna scorciatoie)
    //    e assenza di "Simula macchina lenta" dai menu utente
    void gotoLineEditMenuStateAndNoSlowMenu()
    {
        MainWindow win;
        win.resize(1100, 700);
        showAndActivate(win);

        // 4a) Verifica assenza "Simula macchina lenta" da TUTTI i menu della finestra
        for (QAction *top : win.menuBar()->actions()) {
            QMenu *m = top->menu();
            if (!m)
                continue;
            for (QAction *a : m->actions()) {
                QVERIFY2(!a->text().contains(QStringLiteral("Simula"), Qt::CaseInsensitive) &&
                             !a->text().contains(QStringLiteral("lenta"), Qt::CaseInsensitive),
                         qPrintable("Voce di debug ancora presente nei menu utente: " + a->text()));
            }
        }

        // 4b) Verifica completezza menu Modifica e scorciatoie nella colonna dedicata (non nel testo!)
        QMenu *editMenu = findMenuByTitle(win.menuBar(), QStringLiteral("Modifica"));
        QVERIFY(editMenu != nullptr);

        QAction *undoAct = findActionByPrefix(editMenu, QStringLiteral("Annulla"));
        QAction *redoAct = findActionByPrefix(editMenu, QStringLiteral("Ripeti"));
        QAction *cutAct = findActionByPrefix(editMenu, QStringLiteral("Taglia"));
        QAction *copyAct = findActionByPrefix(editMenu, QStringLiteral("Copia"));
        QAction *pasteAct = findActionByPrefix(editMenu, QStringLiteral("Incolla"));
        QAction *selAllAct = findActionByPrefix(editMenu, QStringLiteral("Seleziona tutto"));
        QAction *findAct = findActionByPrefix(editMenu, QStringLiteral("Trova…"));
        QAction *replaceAct = findActionByPrefix(editMenu, QStringLiteral("Sostituisci…"));
        QAction *gotoAct = findActionByPrefix(editMenu, QStringLiteral("Vai alla riga"));
        QAction *quickOpenAct = findActionByPrefix(editMenu, QStringLiteral("Cerca file"));
        QAction *langAct = findActionByPrefix(editMenu, QStringLiteral("Cambia linguaggio"));

        QVERIFY(undoAct && redoAct && cutAct && copyAct && pasteAct && selAllAct);
        QVERIFY(findAct && replaceAct && gotoAct && quickOpenAct && langAct);

        QCOMPARE(findAct->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_F));
        QCOMPARE(replaceAct->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_H));
        QCOMPARE(gotoAct->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_G));
        QCOMPARE(quickOpenAct->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_P));
        QCOMPARE(langAct->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_L));
        QVERIFY2(!quickOpenAct->text().contains(QStringLiteral("Ctrl+P")),
                 qPrintable("Ctrl+P non deve stare nel testo della voce: " + quickOpenAct->text()));
        QVERIFY2(!langAct->text().contains(QStringLiteral("Ctrl+L")),
                 qPrintable("Ctrl+L non deve stare nel testo della voce: " + langAct->text()));

        // Stato abilitato su foglio vuoto
        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        ed->setFocus();
        QApplication::clipboard()->setText(QString());
        emit editMenu->aboutToShow();
        QVERIFY(!undoAct->isEnabled());
        QVERIFY(!redoAct->isEnabled());
        QVERIFY(!cutAct->isEnabled());
        QVERIFY(!copyAct->isEnabled());
        QVERIFY(!pasteAct->isEnabled());
        QVERIFY(!selAllAct->isEnabled());
        QVERIFY(findAct->isEnabled());
        QVERIFY(replaceAct->isEnabled());
        QVERIFY(gotoAct->isEnabled());

        // Digita testo e seleziona una parte -> Annulla, Taglia, Copia, Seleziona tutto si abilitano
        QTest::keyClicks(ed, "prima riga");
        QTest::keyClick(ed, Qt::Key_Return);
        QTest::keyClicks(ed, "seconda riga");
        ed->setSelection(0, 0, 0, 5);
        QApplication::clipboard()->setText(QStringLiteral("appunti"));
        emit editMenu->aboutToShow();
        QVERIFY(undoAct->isEnabled());
        QVERIFY(!redoAct->isEnabled());
        QVERIFY(cutAct->isEnabled());
        QVERIFY(copyAct->isEnabled());
        QVERIFY(pasteAct->isEnabled());
        QVERIFY(selAllAct->isEnabled());

        // Annulla via azione di menu -> poi Ripeti si abilita
        undoAct->trigger();
        emit editMenu->aboutToShow();
        QVERIFY(redoAct->isEnabled());
        redoAct->trigger();

        // Sola lettura: Taglia, Incolla, Annulla, Ripeti, Sostituisci disabilitati; Copia e Trova abilitati!
        ed->setSelection(0, 0, 0, 5);
        ed->setReadOnly(true);
        emit editMenu->aboutToShow();
        QVERIFY(!undoAct->isEnabled());
        QVERIFY(!redoAct->isEnabled());
        QVERIFY(!cutAct->isEnabled());
        QVERIFY(copyAct->isEnabled());
        QVERIFY(!pasteAct->isEnabled());
        QVERIFY(findAct->isEnabled());
        QVERIFY(!replaceAct->isEnabled());
        QVERIFY(gotoAct->isEnabled());
        ed->setReadOnly(false);

        // 4c) Vai alla riga (Ctrl+G) tramite il vero dialogo modale
        QStringList lines;
        for (int i = 1; i <= 100; ++i)
            lines << QStringLiteral("riga_%1_contenuto_esempio").arg(i);
        ed->setText(lines.join('\n'));
        ed->setCursorPosition(0, 0);
        ed->setFocus();

        QTimer::singleShot(120, &win, [&] {
            auto *dlg = qobject_cast<GotoLineDialog *>(QApplication::activeModalWidget());
            if (!dlg)
                return;
            dlg->lineInput()->setText(QStringLiteral("42:6"));
            QTest::keyClick(dlg->lineInput(), Qt::Key_Return);
        });
        QTest::keyClick(ed, Qt::Key_G, Qt::ControlModifier);
        QCoreApplication::processEvents();

        int ln = 0, col = 0;
        ed->getCursorPosition(&ln, &col);
        QCOMPARE(ln, 41);  // 42 (1-based) -> 41 (0-based)
        QCOMPARE(col, 5);  // 6 (1-based) -> 5 (0-based)

        // Parsing unitario di GotoLineDialog::parseTarget
        int pLine = 0, pCol = 0;
        QVERIFY(GotoLineDialog::parseTarget(QStringLiteral("15"), 100, pLine, pCol));
        QCOMPARE(pLine, 15);
        QCOMPARE(pCol, 0);
        QVERIFY(!GotoLineDialog::parseTarget(QStringLiteral("0"), 100, pLine, pCol));
        QVERIFY(!GotoLineDialog::parseTarget(QStringLiteral("101"), 100, pLine, pCol));
        QVERIFY(!GotoLineDialog::parseTarget(QStringLiteral("abc"), 100, pLine, pCol));
    }

    // 5. Le scorciatoie (Ctrl+C, Ctrl+Z, Ctrl+F, Ctrl+G) NON devono rubare tasti al terminale!
    void terminalKeysNotStolenByMenuShortcuts()
    {
        QTemporaryDir dir;
        const QString logPath = dir.path() + "/keys.txt";
        const QString pyScript = dir.path() + "/capture_keys.py";
        writeFile(pyScript,
                  QStringLiteral(
                      "import os, sys, tty, termios\n"
                      "fd = sys.stdin.fileno()\n"
                      "old = termios.tcgetattr(fd)\n"
                      "try:\n"
                      "    tty.setraw(fd)\n"
                      "    with open(%1, 'w', buffering=1) as out:\n"
                      "        out.write('READY\\n')\n"
                      "        for _ in range(4):\n"
                      "            b = os.read(fd, 1)\n"
                      "            if not b:\n"
                      "                break\n"
                      "            out.write(f'{b[0]:02x}\\n')\n"
                      "finally:\n"
                      "    termios.tcsetattr(fd, termios.TCSADRAIN, old)\n")
                      .arg(QLatin1String("'") + logPath + QLatin1String("'"))
                      .toUtf8());

        MainWindow win;
        win.resize(1100, 750);
        showAndActivate(win);

        // Scrive qualcosa nell'editor così possiamo verificare che Ctrl+Z nel terminale NON faccia Undo nell'editor
        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        ed->setFocus();
        QTest::keyClicks(ed, "NON_ANNULLARE");
        QCOMPARE(ed->text(), QStringLiteral("NON_ANNULLARE"));

        // Avvia il catturatore raw nel terminale del pannello inferiore
        win.setBottomPanelVisible(true);
        win.bottomPanel()->showView(BottomPanel::View::Terminal);
        TerminalWidget *term = win.bottomPanel()->shellTerminal();
        QVERIFY(term != nullptr);
        QTest::qWait(120);
        QVERIFY(term->startProcess(QStringLiteral("python3"), {pyScript}, dir.path()));
        QVERIFY(spinUntil([&] {
            QFile f(logPath);
            return f.open(QIODevice::ReadOnly) && f.readAll().contains("READY");
        }, 4000));

        term->focusTerminal();
        QCoreApplication::processEvents();
        QWidget *termFocus = QApplication::focusWidget();
        QVERIFY(termFocus != nullptr);

        // Invia Ctrl+C (03), Ctrl+Z (1a), Ctrl+F (06), Ctrl+G (07) al terminale focalizzato!
        QTest::keyClick(termFocus, Qt::Key_C, Qt::ControlModifier);
        QTest::keyClick(termFocus, Qt::Key_Z, Qt::ControlModifier);
        QTest::keyClick(termFocus, Qt::Key_F, Qt::ControlModifier);
        QTest::keyClick(termFocus, Qt::Key_G, Qt::ControlModifier);
        QCoreApplication::processEvents();

        // Nessuna barra Trova o dialogo Vai alla riga deve essersi aperto, e l'editor deve essere intatto!
        QVERIFY2(!win.findReplaceBar() || !win.findReplaceBar()->isVisible(),
                 "Ctrl+F dal terminale ha aperto la barra Trova invece di andare al terminale!");
        QVERIFY2(QApplication::activeModalWidget() == nullptr,
                 "Ctrl+G dal terminale ha aperto un dialogo invece di andare al terminale!");
        QCOMPARE(ed->text(), QStringLiteral("NON_ANNULLARE"));

        // Verifica che TUTTI E 4 i byte di controllo siano arrivati al processo nel PTY!
        QByteArray captured;
        QVERIFY2(spinUntil([&] {
            QFile f(logPath);
            if (!f.open(QIODevice::ReadOnly))
                return false;
            captured = f.readAll();
            return captured.contains("03\n") && captured.contains("1a\n") &&
                   captured.contains("06\n") && captured.contains("07\n");
        }, 4000),
                 qPrintable("Byte ricevuti nel PTY: " + QString::fromUtf8(captured)));
    }

    // 6. C1 (g7.sh / g3.sh): dopo ogni dialogo o barra (Ctrl+G, Trova, Sostituisci, Ctrl+L, Ctrl+P)
    //    il fuoco torna all'editor con cursore visibile (SCI_GETFOCUS == 1) e scorciatoie (Ctrl+J) attive!
    void focusCursorAndShortcutsRestoredAfterDialogsAndBars()
    {
        QTemporaryDir dir;
        QStringList nums;
        nums.reserve(500);
        for (int i = 1; i <= 500; ++i)
            nums << QString::number(i);
        const QString fileA = dir.path() + QStringLiteral("/n.txt");
        const QString fileB = dir.path() + QStringLiteral("/b.txt");
        writeFile(fileA, nums.join('\n').toUtf8());
        writeFile(fileB, QByteArray("uno\ndue\ntre\n"));

        MainWindow win;
        win.resize(1100, 720);
        showAndActivate(win);
        win.openFolder(dir.path(), true);
        win.openFile(fileA, true, false);
        QVERIFY(spinUntil([&] { return win.editor() && win.fileLoaded(); }, 4000));

        auto verifyEditorFocusAndCtrlJ = [&](const char *phase) {
            LatexEditor *ed = win.editor();
            QVERIFY2(ed != nullptr, phase);
            QVERIFY2(spinUntil([&] {
                return win.isActiveWindow() && ed->hasFocus() &&
                       ed->SendScintilla(QsciScintillaBase::SCI_GETFOCUS) != 0;
            }, 1500),
                     qPrintable(QStringLiteral("%1: active=%2 hasFocus=%3 sciFocus=%4 focusWidget=%5")
                                    .arg(QLatin1String(phase))
                                    .arg(win.isActiveWindow())
                                    .arg(ed->hasFocus())
                                    .arg(ed->SendScintilla(QsciScintillaBase::SCI_GETFOCUS))
                                    .arg(QApplication::focusWidget()
                                             ? QString::fromLatin1(QApplication::focusWidget()->metaObject()->className())
                                             : QStringLiteral("null"))));

            // Ctrl+J deve aprire davvero il terminale (non fallire silenziosamente!)
            const bool wasOpen = win.bottomPanelVisible();
            QTest::keyClick(ed, Qt::Key_J, Qt::ControlModifier);
            QVERIFY2(spinUntil([&] { return win.bottomPanelVisible() != wasOpen; }, 1500),
                     qPrintable(QStringLiteral("%1: Ctrl+J non ha aperto/chiuso il terminale!").arg(QLatin1String(phase))));
            // Richiude il terminale se lo abbiamo aperto, riportando il fuoco all'editor
            if (win.bottomPanelVisible()) {
                win.setBottomPanelVisible(false);
                QVERIFY(spinUntil([&] { return !win.bottomPanelVisible() && ed->hasFocus(); }, 1500));
            }
        };

        LatexEditor *ed = win.editor();
        ed->setFocus();
        QCoreApplication::processEvents();

        // 6a) Ctrl+G -> digita "321" + Invio (riproduzione esatta di g7.sh / g3.sh!)
        QTimer::singleShot(80, [&] {
            auto *dlg = qobject_cast<GotoLineDialog *>(QApplication::activeModalWidget());
            if (!dlg)
                return;
            QLineEdit *in = dlg->findChild<QLineEdit *>();
            if (in) {
                in->selectAll();
                QTest::keyClicks(in, QStringLiteral("321"));
                QTest::keyClick(in, Qt::Key_Return);
            }
        });
        QTest::keyClick(ed, Qt::Key_G, Qt::ControlModifier);
        QTest::qWait(250);
        int ln = 0, col = 0;
        ed->getCursorPosition(&ln, &col);
        QCOMPARE(ln, 320);
        verifyEditorFocusAndCtrlJ("dopo Ctrl+G Invio");

        // 6b) Ctrl+G -> Esc
        QTimer::singleShot(80, [&] {
            if (QWidget *dlg = QApplication::activeModalWidget())
                QTest::keyClick(dlg, Qt::Key_Escape);
        });
        QTest::keyClick(ed, Qt::Key_G, Qt::ControlModifier);
        QTest::qWait(250);
        verifyEditorFocusAndCtrlJ("dopo Ctrl+G Esc");

        // 6c) Trova (Ctrl+F -> Esc) e Sostituisci (Ctrl+H -> Esc)
        QTest::keyClick(ed, Qt::Key_F, Qt::ControlModifier);
        QVERIFY(spinUntil([&] { return win.findReplaceBar() && win.findReplaceBar()->isVisible(); }, 1500));
        QTest::keyClick(win.findReplaceBar()->findInput(), Qt::Key_Escape);
        QTest::qWait(120);
        verifyEditorFocusAndCtrlJ("dopo Ctrl+F Esc");

        QTest::keyClick(ed, Qt::Key_H, Qt::ControlModifier);
        QVERIFY(spinUntil([&] { return win.findReplaceBar() && win.findReplaceBar()->isReplaceMode(); }, 1500));
        QTest::keyClick(win.findReplaceBar()->findInput(), Qt::Key_Escape);
        QTest::qWait(120);
        verifyEditorFocusAndCtrlJ("dopo Ctrl+H Esc");

        // 6d) Scelta linguaggio (Ctrl+L -> Esc)
        QTest::keyClick(ed, Qt::Key_L, Qt::ControlModifier);
        QVERIFY(spinUntil([&] { return QApplication::activePopupWidget() != nullptr; }, 1500));
        QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Escape);
        QTest::qWait(200);
        verifyEditorFocusAndCtrlJ("dopo Ctrl+L Esc");

        // 6e) QuickOpen (Ctrl+P -> Esc, poi Ctrl+P -> apre b.txt)
        QTest::keyClick(ed, Qt::Key_P, Qt::ControlModifier);
        QVERIFY(spinUntil([&] { return QApplication::activePopupWidget() != nullptr; }, 1500));
        QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Escape);
        QTest::qWait(200);
        verifyEditorFocusAndCtrlJ("dopo Ctrl+P Esc");

        QTest::keyClick(ed, Qt::Key_P, Qt::ControlModifier);
        QVERIFY(spinUntil([&] { return QApplication::activePopupWidget() != nullptr; }, 1500));
        QWidget *qo = QApplication::activePopupWidget();
        QLineEdit *qoIn = qo->findChild<QLineEdit *>();
        QVERIFY(qoIn != nullptr);
        QTest::keyClicks(qoIn, QStringLiteral("b.txt"));
        QTest::qWait(250);
        QTest::keyClick(qoIn, Qt::Key_Return);
        QVERIFY(spinUntil([&] {
            return win.activeTab() && win.activeTab()->filePath.endsWith(QStringLiteral("b.txt")) && win.fileLoaded();
        }, 3000));
        QTest::qWait(200);
        verifyEditorFocusAndCtrlJ("dopo Ctrl+P apri file");
    }

    // 7. C2 (g1.sh): ordine di tabulazione logico in tutta la barra Trova/Sostituisci (Tab e Shift+Tab)
    void findBarTabOrderForwardAndBackward()
    {
        MainWindow win;
        win.resize(1100, 700);
        showAndActivate(win);

        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        ed->setText(QStringLiteral("alfa beta\nAlfa gamma\nalfabeto\nalfa\n"));
        ed->setCursorPosition(0, 0);
        ed->setFocus();
        QCoreApplication::processEvents();

        // Scenario g1.sh: Ctrl+H -> digita "alfa" -> Tab -> digita "omega" -> deve finire nel campo Sostituisci!
        QTest::keyClick(ed, Qt::Key_H, Qt::ControlModifier);
        QCoreApplication::processEvents();
        FindReplaceBar *bar = win.findReplaceBar();
        QVERIFY(bar && bar->isVisible() && bar->isReplaceMode());
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(bar->findInput()));

        QTest::keyClicks(bar->findInput(), QStringLiteral("alfa"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 4; }, 3000));

        // Tab dal campo Trova deve portare SUBITO al campo Sostituisci!
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
        QCoreApplication::processEvents();
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(bar->replaceInput()));

        QTest::keyClicks(bar->replaceInput(), QStringLiteral("omega"));
        QCOMPARE(bar->replaceInput()->text(), QStringLiteral("omega"));

        // Prosegue con Tab attraverso tutta la barra in ordine logico
        const QList<QWidget *> expectedReplaceOrder = {
            bar->replaceButton(),
            bar->replaceAllButton(),
            bar->caseButton(),
            bar->wordButton(),
            bar->regexButton(),
            bar->prevButton(),
            bar->nextButton(),
            bar->closeButton(),
        };
        for (QWidget *w : expectedReplaceOrder) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
            QCoreApplication::processEvents();
            QCOMPARE(QApplication::focusWidget(), w);
        }

        // Shift+Tab deve ripercorrere esattamente l'ordine inverso fino a Trova!
        for (int i = expectedReplaceOrder.size() - 2; i >= 0; --i) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab, Qt::ShiftModifier);
            QCoreApplication::processEvents();
            QCOMPARE(QApplication::focusWidget(), expectedReplaceOrder[i]);
        }
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(bar->replaceInput()));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(bar->findInput()));

        // Anche in modalità solo Trova (Ctrl+F), Tab passa logicamente ai toggle e alla navigazione
        bar->setReplaceMode(false);
        bar->findInput()->setFocus();
        QCoreApplication::processEvents();
        const QList<QWidget *> expectedFindOnlyOrder = {
            bar->caseButton(),
            bar->wordButton(),
            bar->regexButton(),
            bar->prevButton(),
            bar->nextButton(),
            bar->closeButton(),
        };
        for (QWidget *w : expectedFindOnlyOrder) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
            QCoreApplication::processEvents();
            QCOMPARE(QApplication::focusWidget(), w);
        }
        for (int i = expectedFindOnlyOrder.size() - 2; i >= 0; --i) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab, Qt::ShiftModifier);
            QCoreApplication::processEvents();
            QCOMPARE(QApplication::focusWidget(), expectedFindOnlyOrder[i]);
        }
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(bar->findInput()));
    }

    // 8. C3: scorciatoie da tastiera Alt+C / Alt+W / Alt+R nella barra Trova (senza scrivere lettere nei campi!)
    //    e suggerimenti (tooltip) sui pulsanti.
    void findBarAltShortcutsToggleOptionsWithoutInsertingChars()
    {
        MainWindow win;
        win.resize(1100, 700);
        showAndActivate(win);

        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        ed->setText(QStringLiteral("alfa beta\nAlfa gamma\nalfabeto\nalfa\n"));
        ed->setCursorPosition(0, 0);
        ed->setFocus();
        QCoreApplication::processEvents();

        QTest::keyClick(ed, Qt::Key_H, Qt::ControlModifier);
        QCoreApplication::processEvents();
        FindReplaceBar *bar = win.findReplaceBar();
        QVERIFY(bar && bar->isVisible());

        // Tooltip dei pulsanti devono indicare le scorciatoie
        QVERIFY(bar->caseButton()->toolTip().contains(QStringLiteral("Alt+C")));
        QVERIFY(bar->wordButton()->toolTip().contains(QStringLiteral("Alt+W")));
        QVERIFY(bar->regexButton()->toolTip().contains(QStringLiteral("Alt+R")));

        QTest::keyClicks(bar->findInput(), QStringLiteral("alfa"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 4; }, 3000));

        // Simula sia QTest::keyClick sia un QKeyEvent X11 reale che porta text="c"/"w"/"r" con AltModifier!
        auto sendAltKey = [](QWidget *target, Qt::Key key, const QString &text) {
            QKeyEvent ov(QEvent::ShortcutOverride, key, Qt::AltModifier, text);
            QApplication::sendEvent(target, &ov);
            if (!ov.isAccepted()) {
                QKeyEvent kp(QEvent::KeyPress, key, Qt::AltModifier, text);
                QApplication::sendEvent(target, &kp);
            } else {
                // Se ShortcutOverride è accettato ma non è un QShortcut, manda anche KeyPress come fa Qt
                QKeyEvent kp(QEvent::KeyPress, key, Qt::AltModifier, text);
                QApplication::sendEvent(target, &kp);
            }
            QCoreApplication::processEvents();
        };

        // Alt+C: attiva distinzione maiuscole senza scrivere 'c' nel campo Trova
        QVERIFY(!bar->caseButton()->isChecked());
        sendAltKey(bar->findInput(), Qt::Key_C, QStringLiteral("c"));
        QVERIFY(bar->caseButton()->isChecked());
        QCOMPARE(bar->findInput()->text(), QStringLiteral("alfa"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 3; }, 3000));

        // Alt+W: attiva parola intera senza scrivere 'w' nel campo Trova
        QVERIFY(!bar->wordButton()->isChecked());
        sendAltKey(bar->findInput(), Qt::Key_W, QStringLiteral("w"));
        QVERIFY(bar->wordButton()->isChecked());
        QCOMPARE(bar->findInput()->text(), QStringLiteral("alfa"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 2; }, 3000));

        // Alt+R: attiva regex senza scrivere 'r' nel campo Trova
        QVERIFY(!bar->regexButton()->isChecked());
        sendAltKey(bar->findInput(), Qt::Key_R, QStringLiteral("r"));
        QVERIFY(bar->regexButton()->isChecked());
        QCOMPARE(bar->findInput()->text(), QStringLiteral("alfa"));

        // Anche con fuoco nel campo Sostituisci: Alt+R disattiva regex senza scrivere 'r'!
        bar->replaceInput()->setFocus();
        bar->replaceInput()->setText(QStringLiteral("omega"));
        QCoreApplication::processEvents();
        sendAltKey(bar->replaceInput(), Qt::Key_R, QStringLiteral("r"));
        QVERIFY(!bar->regexButton()->isChecked());
        QCOMPARE(bar->replaceInput()->text(), QStringLiteral("omega"));

        // Ripristina i toggle per pulizia
        sendAltKey(bar->findInput(), Qt::Key_W, QStringLiteral("w"));
        sendAltKey(bar->findInput(), Qt::Key_C, QStringLiteral("c"));
        QVERIFY(!bar->wordButton()->isChecked());
        QVERIFY(!bar->caseButton()->isChecked());
    }

    // 9. E3 (x1.sh): Sostituisci tutto su 200.001 occorrenze fuori dal thread grafico,
    //    in un solo passo di annullamento e senza bloccare la GUI!
    void x1_replaceAll200001AsyncSingleUndoAndResponsive()
    {
        MainWindow win;
        win.resize(1100, 700);
        showAndActivate(win);

        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        QByteArray buf;
        buf.reserve(200001 * 2);
        for (int i = 0; i < 200001; ++i)
            buf.append("a\n");
        ed->setUtf8Text(buf);
        ed->setCursorPosition(0, 0);
        ed->setFocus();
        QCoreApplication::processEvents();

        QTest::keyClick(ed, Qt::Key_H, Qt::ControlModifier);
        QCoreApplication::processEvents();
        FindReplaceBar *bar = win.findReplaceBar();
        QVERIFY(bar && bar->isVisible() && bar->isReplaceMode());

        bar->findInput()->setText(QStringLiteral("a"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 200001; }, 5000));
        bar->replaceInput()->setText(QStringLiteral("b"));

        // Watchdog GUI durante Sostituisci tutto (verifica nessun congelamento lungo del thread grafico)
        QElapsedTimer gapTimer;
        gapTimer.start();
        qint64 maxGapMs = 0;
        QTimer wd;
        wd.setInterval(10);
        connect(&wd, &QTimer::timeout, [&] {
            maxGapMs = qMax(maxGapMs, gapTimer.restart());
        });
        wd.start();

        bar->replaceAllButton()->click();
        QVERIFY(spinUntil([&] { return !bar->isReplaceRunning() && ed->utf8Text().startsWith("b\n"); }, 5000));
        wd.stop();

        const QByteArray after = ed->utf8Text();
        QVERIFY2(after.count("a\n") == 0,
                 qPrintable(QStringLiteral("Rimaste %1 occorrenze 'a' non sostituite!").arg(after.count("a\n"))));
        QCOMPARE(after.count("b\n"), 200001);
        QVERIFY2(maxGapMs < 250,
                 qPrintable(QStringLiteral("La GUI si è bloccata per %1 ms durante Sostituisci tutto!").arg(maxGapMs)));

        // Un solo passo di annullamento ripristina TUTTE le 200.001 occorrenze!
        ed->setFocus();
        QTest::keyClick(ed, Qt::Key_Z, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(ed->utf8Text(), buf);
    }

    // 10. E3: Sostituisci NON deve mai agire su risultati superati (cambio query o modifica buffer)
    void replaceRefusesStaleQueryOrRevision()
    {
        MainWindow win;
        win.resize(1100, 700);
        showAndActivate(win);

        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        // Buffer abbastanza grande da far sì che la ricerca asincrona non termini prima del click immediato
        QString text = QStringLiteral("rosso blu rosso\n") + QString(150000, QLatin1Char('x')) + QStringLiteral("\n");
        ed->setText(text);
        ed->setCursorPosition(0, 0);
        ed->setFocus();
        QCoreApplication::processEvents();

        QTest::keyClick(ed, Qt::Key_H, Qt::ControlModifier);
        QCoreApplication::processEvents();
        FindReplaceBar *bar = win.findReplaceBar();
        QVERIFY(bar && bar->isVisible());

        bar->findInput()->setText(QStringLiteral("rosso"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 2; }, 3000));
        QCOMPARE(ed->selectedText(), QStringLiteral("rosso"));

        bar->replaceInput()->setText(QStringLiteral("GIALLO"));

        // Cambia la query in "verde" (che NON esiste) e chiama IMMEDIATAMENTE replaceOne()
        // mentre "rosso" è ancora selezionato nell'editor!
        bar->findInput()->setText(QStringLiteral("verde"));
        const bool replacedStale = bar->replaceOne();
        QVERIFY2(!replacedStale, "replaceOne() ha sostituito un risultato superato dopo cambio query!");
        QVERIFY2(!ed->text().startsWith(QStringLiteral("GIALLO")),
                 "Il testo 'rosso' è stato sostituito sotto una ricerca di 'verde'!");
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 0; }, 3000));

        // Ripristina ricerca su "rosso", poi modifica il buffer nella finestra di debounce (80 ms):
        // replaceOne() deve rifiutare finché la ricerca non si è riallineata alla nuova revisione!
        bar->findInput()->setText(QStringLiteral("rosso"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 2; }, 3000));
        ed->insertAt(QStringLiteral("Z"), 0, 10);
        const bool replacedAfterEdit = bar->replaceOne();
        QVERIFY2(!replacedAfterEdit, "replaceOne() ha operato su offset superati dopo una modifica del buffer!");
    }

    // 11. E3: Regex a lunghezza zero a fine file (\z) e lookaround con cattura ((?<=a)(b) -> $1!)
    void regexZeroLengthEofAndLookaroundReplacement()
    {
        MainWindow win;
        win.resize(1100, 700);
        showAndActivate(win);

        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        ed->setText(QStringLiteral("ciao"));
        ed->setCursorPosition(0, 0);
        ed->setFocus();
        QCoreApplication::processEvents();

        QTest::keyClick(ed, Qt::Key_H, Qt::ControlModifier);
        QCoreApplication::processEvents();
        FindReplaceBar *bar = win.findReplaceBar();
        QVERIFY(bar && bar->isVisible());
        bar->regexButton()->setChecked(true);

        // \z deve emettere 1 match vuoto a fine file e terminare normalmente (NON "Troppo complessa"!)
        bar->findInput()->setText(QStringLiteral("\\z"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning(); }, 3000));
        QVERIFY2(!bar->lastHadComplexityLimit(), "Regex \\z a fine file ha erroneamente segnalato limite complessità!");
        QCOMPARE(bar->totalMatchCount(), 1);

        // Lookaround (?<=a)(b) -> $1! su "ab" deve produrre "ab!" in ENTRAMBI i backend (PCRE2 e Qt)
        ed->setText(QStringLiteral("ab"));
        ed->setCursorPosition(0, 0);
        bar->findInput()->setText(QStringLiteral("(?<=a)(b)"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 1; }, 3000));
        bar->replaceInput()->setText(QStringLiteral("$1!"));
        QVERIFY(bar->replaceOne());
        QCOMPARE(ed->text(), QStringLiteral("ab!"));

        // Anche con Sostituisci tutto
        ed->setText(QStringLiteral("ab xb ab"));
        bar->findInput()->setText(QStringLiteral("(?<=a)(b)"));
        QVERIFY(spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() == 2; }, 3000));
        bar->replaceAllButton()->click();
        QVERIFY(spinUntil([&] { return !bar->isReplaceRunning() && ed->text() == QStringLiteral("ab! xb ab!"); }, 3000));
        QCOMPARE(ed->text(), QStringLiteral("ab! xb ab!"));
    }
};

QTEST_MAIN(FindEditTests)
#include "find_edit_tests.moc"
