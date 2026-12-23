// Gesti di scrittura e di compilazione su progetti LaTeX locali.
#include "latex_paint_probe.h"
#include "LatexContext.h"
#include "LatexCoordinator.h"
#include <QMimeData>
#include <QContextMenuEvent>
#include <QAction>
#include <QMenu>
#include <QStatusBar>
#include "EditorTabStrip.h"
#include "FindReplaceBar.h"
#include "MarkdownPreviewPane.h"
#include "PdfCoordinator.h"
#include "PdfPreviewPane.h"
#include "LatexEditor.h"
#include "MainWindow.h"
#include "PdfView.h"
#include "PreviewController.h"
#include "SyncTex.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QPdfWriter>
#include <QElapsedTimer>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTest>

namespace {
void prepare(LatexEditor &ed, const QString &before = {}, const QString &after = {})
{
    ed.resize(800, 480);
    ed.show();
    ed.setUtf8Text((before + after).toUtf8());
    ed.SendScintilla(QsciScintillaBase::SCI_GOTOPOS, (unsigned long)before.toUtf8().size());
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.flush();
}

const QByteArray simpleDoc = "\\documentclass{article}\n\\begin{document}\nUna frase.\n\\end{document}\n";

void openTex(MainWindow &win, const QString &path)
{
    win.resize(1200, 800);
    win.show();
    QVERIFY(QTest::qWaitForWindowExposed(&win));
    win.openFile(path, true, false);
    QTRY_VERIFY(win.fileLoaded() && win.editor());
    win.editor()->setFocus();
}

QMenu *spellingMenu(LatexEditor &ed, int pos)
{
    const QPoint point(ed.SendScintilla(ed.SCI_POINTXFROMPOSITION, 0UL, pos + 2),
               ed.SendScintilla(ed.SCI_POINTYFROMPOSITION, 0UL, pos + 2) + 2);
    QContextMenuEvent menuEvent(QContextMenuEvent::Mouse, point, ed.viewport()->mapToGlobal(point));
    QApplication::sendEvent(ed.viewport(), &menuEvent);
    return qobject_cast<QMenu *>(QApplication::activePopupWidget());
}

QString pdfText(const QString &path)
{
    QPdfDocument pdf;
    if (pdf.load(path) != QPdfDocument::Error::None)
        return {};
    QString text;
    for (int page = 0; page < pdf.pageCount(); ++page)
        text += pdf.getAllText(page).text() + '\n';
    return text;
}
}

class OverleafParityTests : public QObject {
    Q_OBJECT
private slots:
    void init() { QSettings().clear(); }

    void environments_data()
    {
        QTest::addColumn<QString>("prefix");
        QTest::addColumn<QString>("opening");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("suffix");
        QTest::addColumn<int>("accept");
        QTest::newRow("tab") << "" << "center" << "center" << "" << int(Qt::Key_Tab);
        QTest::newRow("invio") << "" << "center" << "center" << "" << int(Qt::Key_Return);
        QTest::newRow("a-mano") << "" << "center" << "center" << "" << 0;
        QTest::newRow("asterisco") << "" << "equation*" << "equation*" << "" << 0;
        QTest::newRow("argomenti") << "" << "minipage}[t]{3cm" << "minipage" << "" << 0;
        QTest::newRow("argomento-annidato") << "" << "tabular}{p{3cm}" << "tabular" << "" << 0;
        QTest::newRow("annidato") << "\\begin{center}\n  " << "center" << "center" << "\n\\end{center}" << 0;
        QTest::newRow("chiusura-commentata") << "% \\end{center}\n" << "center" << "center" << "" << 0;
    }

    void environments()
    {
        QFETCH(QString, prefix);
        QFETCH(QString, opening);
        QFETCH(QString, name);
        QFETCH(QString, suffix);
        QFETCH(int, accept);
        LatexEditor ed;
        prepare(ed, prefix, suffix);
        if (accept) {
            QTest::keyClicks(&ed, "\\begin");
            QTest::keyClick(&ed, Qt::Key(accept));
            QTest::keyClicks(&ed, opening);
            QTest::keyClick(&ed, Qt::Key(accept));
        } else {
            QTest::keyClicks(&ed, "\\begin{" + opening + "}");
            QTest::keyClick(&ed, Qt::Key_Return);
        }
        QTest::keyClicks(&ed, "x");
        const QString indent = prefix.section('\n', -1);
        QCOMPARE(ed.text(), prefix + "\\begin{" + opening + "}\n" + indent + "  x\n" + indent +
                            "\\end{" + name + "}" + suffix);
    }

    void renameEnvironment()
    {
        LatexEditor ed;
        prepare(ed, "\\begin{center}\nx\n\\end{center}");
        ed.setSelection(0, 7, 0, 13);
        QTest::keyClicks(&ed, "quote");
        QCOMPARE(ed.text(), QString("\\begin{quote}\nx\n\\end{quote}"));
    }

    void continueList_data()
    {
        QTest::addColumn<QString>("env");
        QTest::addColumn<bool>("empty");
        for (const QString &env : {QString("itemize"), QString("enumerate"), QString("description")}) {
            QTest::newRow(qPrintable(env)) << env << false;
            QTest::newRow(qPrintable(env + "-secondo-invio")) << env << true;
        }
    }

    void continueList()
    {
        QFETCH(QString, env);
        QFETCH(bool, empty);
        const QString first = "\\begin{" + env + "}\n  \\item" +
                              (env == "description" ? "[voce]" : "") + " uno";
        const QString tail = "\n\\end{" + env + "}";
        LatexEditor ed;
        // Stato subito prima del primo o del secondo Invio, per provare le due azioni indipendentemente.
        prepare(ed, first + (empty ? "\n  \\item " : ""), tail);
        QTest::keyClick(&ed, Qt::Key_Return);
        if (empty) {
            QCOMPARE(ed.text().count("\\item"), 1);
        } else {
            QVERIFY(ed.text().startsWith(first + "\n  \\item") && ed.text().endsWith(tail));
        }
    }

    void pairs_data()
    {
        QTest::addColumn<QString>("pair");
        QTest::addColumn<QString>("gesture");
        for (const QString &pair : QStringList{"()", "[]", "{}", "$$"})
            for (const QString &gesture : QStringList{"apri", "scavalca", "cancella", "racchiudi", "annulla"})
                QTest::newRow(qPrintable(pair + gesture)) << pair << gesture;
    }

    void pairs()
    {
        QFETCH(QString, pair);
        QFETCH(QString, gesture);
        LatexEditor ed;
        QString want;
        if (gesture == "scavalca" || gesture == "cancella") {
            prepare(ed, pair.left(1), pair.right(1));
            if (gesture == "cancella")
                QTest::keyClick(&ed, Qt::Key_Backspace);
            else {
                QTest::keyClicks(&ed, pair.right(1) + "z");
                want = pair + "z";
            }
        } else if (gesture == "racchiudi") {
            prepare(ed, "caffè");
            ed.selectAll();
            QTest::keyClicks(&ed, pair.left(1));
            want = pair.left(1) + "caffè" + pair.right(1);
        } else {
            prepare(ed);
            QTest::keyClicks(&ed, pair.left(1));
            want = pair;
        }
        QCOMPARE(ed.text(), want);
        if (gesture == "annulla" || gesture == "racchiudi" || gesture == "cancella") {
            QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
            const QString original = gesture == "racchiudi" ? QString("caffè") : gesture == "cancella" ? pair : QString();
            QCOMPARE(ed.text(), original);
        }
    }

    void undoInsertion_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<int>("key");
        QTest::addColumn<QString>("after");
        QTest::newRow("ambiente") << "\\begin{center}" << int(Qt::Key_Return) << "\\begin{center}\n  \n\\end{center}";
        QTest::newRow("rientro") << "  testo" << int(Qt::Key_Return) << "  testo\n  ";
        QTest::newRow("snippet") << "\\fra" << int(Qt::Key_Tab) << "$\\frac{}{}$";
    }

    void undoInsertion()
    {
        QFETCH(QString, before);
        QFETCH(int, key);
        QFETCH(QString, after);
        LatexEditor ed;
        prepare(ed);
        QTest::keyClicks(&ed, before);
        QTest::keyClick(&ed, Qt::Key(key));
        QCOMPARE(ed.text(), after);
        QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed.text(), before);
        QTest::keyClicks(&ed, "!");
        QCOMPARE(ed.text(), before + "!");
    }

    void commentSelection()
    {
        LatexEditor ed;
        prepare(ed, "uno\ndue\ntre");
        ed.setSelection(0, 0, 2, 0);
        QTest::keyClick(&ed, Qt::Key_Slash, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString("% uno\n% due\ntre"));
        QTest::keyClick(&ed, Qt::Key_Slash, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString("uno\ndue\ntre"));
    }

    void styleShortcut_data()
    {
        QTest::addColumn<int>("key");
        QTest::addColumn<QString>("cmd");
        QTest::addColumn<bool>("selected");
        QTest::newRow("grassetto") << int(Qt::Key_B) << "\\textbf" << false;
        QTest::newRow("grassetto-selezione") << int(Qt::Key_B) << "\\textbf" << true;
        QTest::newRow("corsivo") << int(Qt::Key_I) << "\\textit" << false;
        QTest::newRow("corsivo-selezione") << int(Qt::Key_I) << "\\textit" << true;
    }

    void styleShortcut()
    {
        QFETCH(int, key);
        QFETCH(QString, cmd);
        QFETCH(bool, selected);
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex");
        QVERIFY(writeFile(path, simpleDoc));
        MainWindow win;
        openTex(win, path);
        LatexEditor *ed = win.editor();
        if (selected)
            ed->setSelection(2, 0, 2, 3);
        else
            ed->setCursorPosition(2, 0);
        QTest::keyClick(ed, Qt::Key(key), Qt::ControlModifier);
        if (!selected)
            QTest::keyClicks(ed, "x");
        QCOMPARE(ed->text(2), selected ? cmd + "{Una} frase.\n" : cmd + "{x}Una frase.\n");
        if (selected) {
            const QString styled = ed->text();
            QTest::keyClick(ed, Qt::Key(key), Qt::ControlModifier);
            QCOMPARE(ed->utf8Text(), simpleDoc);
            QTest::keyClick(ed, Qt::Key_Z, Qt::ControlModifier);
            QCOMPARE(ed->text(), styled);
            QTest::keyClick(ed, Qt::Key_Z, Qt::ControlModifier);
            QCOMPARE(ed->utf8Text(), simpleDoc);
        }
    }

    void multilineMathAndMacro()
    {
        LatexEditor ed;
        prepare(ed, "\\newcommand{\\miaregola}[1]{\\sqrt{#1}}\n\\begin{align*}\nx &= 1 \\\\\n  ", "\n\\end{align*}");
        QTest::keyClicks(&ed, "\\miareg");
        QCOMPARE(ed.completionItems().value(0), QString("\\miaregola"));
        QTest::keyClick(&ed, Qt::Key_Tab);
        QTest::keyClicks(&ed, "y");
        QVERIFY2(ed.text().endsWith("\n  \\miaregola{y}\n\\end{align*}"), qPrintable(ed.text()));
    }

    void projectCompletion_data()
    {
        QTest::addColumn<QString>("cmd");
        QTest::addColumn<QString>("value");
        QTest::addColumn<bool>("file");
        QTest::newRow("etichetta") << "ref" << "remota" << false;
        QTest::newRow("equazione") << "eqref" << "remota" << false;
        QTest::newRow("bibliografia") << "cite" << "remolibro" << false;
        QTest::newRow("sorgente") << "input" << "remocap" << true;
        QTest::newRow("immagine") << "includegraphics" << "remofig.png" << true;
        QTest::newRow("pacchetto") << "usepackage" << "remostile" << true;
        QTest::newRow("classe") << "documentclass" << "remoclasse" << true;
    }

    void projectCompletion()
    {
        QFETCH(QString, cmd);
        QFETCH(QString, value);
        QFETCH(bool, file);
        QTemporaryDir dir;
        QVERIFY(writeFile(dir.filePath("main.tex"), "\\documentclass{article}\n\\begin{document}\n"
                          "\\input{remocap}\n\\input{attivo}\n\\bibliography{fonti}\n\\end{document}\n"));
        QVERIFY(writeFile(dir.filePath("remocap.tex"), "\\section{Due}\\label{remota}\n"));
        QVERIFY(writeFile(dir.filePath("fonti.bib"), "@book{remolibro, title={Titolo}}\n"));
        QVERIFY(writeFile(dir.filePath("attivo.tex"), "Testo\n"));
        QVERIFY(writeFile(dir.filePath("remostile.sty"), "\\ProvidesPackage{remostile}"));
        QVERIFY(writeFile(dir.filePath("remoclasse.cls"), "\\ProvidesClass{remoclasse}"));
        QImage img(8, 8, QImage::Format_RGB32);
        img.fill(Qt::red);
        QVERIFY(img.save(dir.filePath("remofig.png")));
        MainWindow win;
        win.openFolder(dir.path(), true);
        openTex(win, dir.filePath("attivo.tex"));
        QCOMPARE(win.currentLatexMainRelPath(), QString("main.tex"));
        LatexEditor *ed = win.editor();
        ed->setCursorPosition(1, 0);
        QTest::keyClicks(ed, "\\" + cmd + "{remo");
        if (file) {
            QTest::keyClick(ed, Qt::Key_Space, Qt::ControlModifier);
            QVERIFY(ed->completionItems().contains(value) || (cmd == "input" && ed->completionItems().contains(value + ".tex")));
        } else {
            // L'indice di progetto arriva da un worker. Riaprire il popup consulta l'indice aggiornato.
            QTRY_VERIFY(([&] {
                QTest::keyClick(ed, Qt::Key_Space, Qt::ControlModifier);
                return ed->completionItems().contains(value);
            })());
        }
        const QString before = ed->text();
        QTest::keyClick(ed, Qt::Key_Tab);
        QCOMPARE(ed->text(1), "\\" + cmd + "{" + value + "}");
        QTest::keyClick(ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed->text(), before);
    }

    void compileShortcut_data()
    {
        QTest::addColumn<int>("key");
        QTest::addColumn<int>("mode");
        QTest::newRow("F5") << int(Qt::Key_F5) << int(PreviewController::Mode::Manual);
        QTest::newRow("ctrl-invio") << int(Qt::Key_Return) << int(PreviewController::Mode::Manual);
        QTest::newRow("salva-manuale") << int(Qt::Key_S) << int(PreviewController::Mode::Manual);
        QTest::newRow("salva-su-salvataggio") << int(Qt::Key_S) << int(PreviewController::Mode::OnSave);
        QTest::newRow("salva-live") << int(Qt::Key_S) << int(PreviewController::Mode::Live);
    }

    void compileShortcut()
    {
        QFETCH(int, key);
        QFETCH(int, mode);
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex");
        QVERIFY(writeFile(path, simpleDoc));
        MainWindow win;
        openTex(win, path);
        QTRY_VERIFY_WITH_TIMEOUT(win.pdfView()->hasDocument(), 30000);
        const auto initial = win.pdfView()->displayedRevision();
        const int jobs = win.preview()->startedJobs();
        win.preview()->setMode(PreviewController::Mode(mode));
        win.editor()->setCursorPosition(2, 0);
        QTest::keyClicks(win.editor(), "Novita ");
        QTest::keyClick(win.editor(), Qt::Key(key), key == Qt::Key_F5 ? Qt::NoModifier : Qt::ControlModifier);
        if (key == Qt::Key_S) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QVERIFY(f.readAll().contains("Novita Una frase."));
        }
        if (key == Qt::Key_S && mode == int(PreviewController::Mode::Manual)) {
            QTest::qWait(win.preview()->debounceMs() + 200);
            QCOMPARE(win.preview()->startedJobs(), jobs);
            QCOMPARE(win.pdfView()->displayedRevision(), initial);
            return;
        }
        if (key == Qt::Key_Return) {
            QTest::qWait(250);
            QVERIFY(win.preview()->startedJobs() > jobs);
        }
        QTRY_VERIFY_WITH_TIMEOUT(win.pdfView()->displayedRevision() > initial, 30000);
        QVERIFY(pdfText(win.lastResult().pdfPath).contains("Novita Una frase."));
    }

    void compileError()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex");
        QVERIFY(writeFile(path, simpleDoc));
        MainWindow win;
        openTex(win, path);
        QTRY_VERIFY_WITH_TIMEOUT(win.pdfView()->hasDocument(), 30000);
        const auto initial = win.pdfView()->displayedRevision();
        LatexEditor *ed = win.editor();
        ed->setCursorPosition(2, 0);
        QTest::keyClicks(ed, "\\comandoignoto ");
        ed->setCursorPosition(0, 0);
        QTest::keyClick(ed, Qt::Key_F5);
        QTRY_VERIFY_WITH_TIMEOUT(!win.lastResult().ok && win.lastResult().rev == ed->revision(), 30000);
        QVERIFY(win.pdfView()->hasDocument());
        QCOMPARE(win.pdfView()->displayedRevision(), initial);
        const QString msg = win.errorText();
        QVERIFY2(msg.contains("main.tex") && msg.contains("riga 3") &&
                 msg.contains("Undefined control sequence", Qt::CaseInsensitive), qPrintable(msg));
        QLabel *link = nullptr;
        for (auto *label : win.findChildren<QLabel *>())
            if (label->text() == msg && label->isVisible())
                link = label;
        QVERIFY(link);
        QTest::mouseClick(link, Qt::LeftButton, {}, QPoint(6, link->height() / 2));
        int line, col;
        ed->getCursorPosition(&line, &col);
        QCOMPARE(line, 2);
    }

    void fullBibliography_data()
    {
        QTest::addColumn<bool>("biber");
        QTest::newRow("bibtex") << false;
        QTest::newRow("biber") << true;
    }

    void fullBibliography()
    {
        QFETCH(bool, biber);
        if (QStandardPaths::findExecutable(biber ? "biber" : "bibtex").isEmpty())
            QSKIP("Backend bibliografico richiesto non installato");
        QTemporaryDir dir;
        const QByteArray pre = biber ? "\\usepackage[backend=biber]{biblatex}\n\\addbibresource{fonti.bib}\n" : "";
        const QByteArray end = biber ? "\\printbibliography" : "\\bibliographystyle{plain}\n\\bibliography{fonti}";
        QVERIFY(writeFile(dir.filePath("main.tex"), "\\documentclass{article}\n" + pre +
                          "\\begin{document}\n\\section{Inizio}\\label{inizio}\n\\input{cap}\n" + end + "\n\\end{document}\n"));
        QVERIFY(writeFile(dir.filePath("cap.tex"), "Sezione~\\ref{inizio}. Citazione~\\cite{libro}.\n"));
        QVERIFY(writeFile(dir.filePath("fonti.bib"), "@book{libro,author={Mario Rossi},title={Algebra},"
                          "publisher={Editore},year={2020}}\n"));
        MainWindow win;
        win.openFolder(dir.path(), true);
        openTex(win, dir.filePath("cap.tex"));
        QCOMPARE(win.currentLatexMainRelPath(), QString("main.tex"));
        win.editor()->setCursorPosition(0, 0);
        QTest::keyClicks(win.editor(), "Bozza ");
        QTest::keyClick(win.editor(), Qt::Key_F5);
        QTRY_VERIFY_WITH_TIMEOUT(win.lastResult().kind == CompileResult::Full &&
                                 win.lastResult().rev == win.editor()->revision(), 60000);
        QVERIFY2(win.lastResult().ok, qPrintable(win.lastResult().log.right(2000)));
        const QString text = pdfText(win.lastResult().pdfPath).simplified();
        QVERIFY2(text.contains("Bozza Sezione 1.") && text.contains("Citazione [1].") &&
                 text.contains("Algebra") && !text.contains("??"), qPrintable(text));
    }

    void syncTexRoundTrip()
    {
        if (!SyncTexRunner::isAvailable())
            QSKIP("synctex non installato");
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex");
        QVERIFY(writeFile(path, "\\documentclass{article}\n\\begin{document}\nPrima frase.\n\n"
                          "Secondo paragrafo da selezionare.\n\nUltima frase.\n\\end{document}"));
        MainWindow win;
        openTex(win, path);
        PdfView *view = win.pdfView();
        QTRY_VERIFY_WITH_TIMEOUT(view->hasDocument(), 30000);
        QSignalSpy forward(win.syncTex(), &SyncTexRunner::forwardReady);
        win.editor()->setCursorPosition(4, 10);
        QTest::keyClick(win.editor(), Qt::Key_J, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(!forward.isEmpty());
        const auto f = forward.first().first().value<SyncTexForwardResult>();
        QVERIFY2(f.ok, qPrintable(f.error));
        QCOMPARE(f.page1Based, 1);
        QPdfDocument pdf;
        QCOMPARE(pdf.load(win.lastResult().pdfPath), QPdfDocument::Error::None);
        const double scale = view->zoomFactor() * 96.0 / 72.0;
        const double pageWidth = pdf.pagePointSize(0).width() * scale;
        const double left = qMax(12.0, (view->viewport()->width() - pageWidth) / 2);
        const QPoint pos = (f.pdfPointRect.center() * scale + QPointF(left, 12)).toPoint()
                           - QPoint(view->horizontalScrollBar()->value(), view->verticalScrollBar()->value());
        QVERIFY(view->viewport()->rect().contains(pos));
        win.editor()->setCursorPosition(0, 0);
        QSignalSpy inverse(win.syncTex(), &SyncTexRunner::inverseReady);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::ControlModifier, pos);
        QTRY_VERIFY(!inverse.isEmpty());
        const auto i = inverse.first().first().value<SyncTexInverseResult>();
        QVERIFY2(i.ok, qPrintable(i.error));
        QCOMPARE(i.absSourcePath, QFileInfo(path).canonicalFilePath());
        QCOMPARE(i.line1Based, 5);
        int line, col;
        win.editor()->getCursorPosition(&line, &col);
        QCOMPARE(line, 4);
    }

    // Documento principale in una sottocartella del progetto aperto.
    void mainInSubfolder_data()
    {
        QTest::addColumn<bool>("full");
        QTest::newRow("anteprima") << false;
        QTest::newRow("completa") << true;
    }

    void mainInSubfolder()
    {
        QFETCH(bool, full);
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("tesi/parti");
        QDir(dir.path()).mkpath("comuni");
        QVERIFY(writeFile(dir.filePath("comuni/macro.tex"), "\\newcommand{\\saluto}{Dalla radice.}\n"));
        QVERIFY(writeFile(dir.filePath("tesi/vicino.tex"), "Accanto al documento.\n"));
        QVERIFY(writeFile(dir.filePath("tesi/parti/uno.tex"), "Capitolo incluso.\n"));
        const QString path = dir.filePath("tesi/main.tex");
        // Tre modi di indicare un file: dalla cartella del documento, con \include, dalla radice del progetto.
        QVERIFY(writeFile(path, "\\documentclass{article}\n\\begin{document}\n\\input{comuni/macro}\n\\saluto\n"
                                "\\input{vicino}\n\\include{parti/uno}\n\\end{document}\n"));
        MainWindow win;
        win.openFolder(dir.path(), true);
        openTex(win, path);
        QCOMPARE(win.currentLatexMainRelPath(), QString("tesi/main.tex"));
        if (full)
            QTest::keyClick(win.editor(), Qt::Key_F5);
        QTRY_VERIFY_WITH_TIMEOUT(win.lastResult().finishedAt > 0 &&
                                 (!full || win.lastResult().kind == CompileResult::Full), 60000);
        QVERIFY2(win.lastResult().ok, qPrintable(win.lastResult().failure + win.lastResult().log.right(1500)));
        const QString text = pdfText(win.lastResult().pdfPath).simplified();
        QVERIFY2(text.contains("Dalla radice.") && text.contains("Accanto al documento.") &&
                 text.contains("Capitolo incluso."), qPrintable(text));
    }

    void syncTexAndErrorsFromSubfolder()
    {
        if (!SyncTexRunner::isAvailable())
            QSKIP("synctex non installato");
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("tesi/parti");
        QDir(dir.path()).mkpath("comuni");
        const QString main = dir.filePath("tesi/main.tex");
        const QStringList parts{dir.filePath("tesi/parti/uno.tex"), dir.filePath("comuni/due.tex")};
        QVERIFY(writeFile(parts[0], "Capitolo incluso.\n"));
        QVERIFY(writeFile(parts[1], "\nTesto comune.\n"));
        QVERIFY(writeFile(main, "\\documentclass{article}\n\\begin{document}\nPrima frase.\n\n"
                                "\\input{parti/uno}\n\n\\input{comuni/due}\n\\end{document}\n"));
        MainWindow win;
        win.openFolder(dir.path(), true);
        openTex(win, main);
        QTRY_VERIFY_WITH_TIMEOUT(win.lastResult().ok, 30000);
        const QString pdf = win.lastResult().pdfPath, mirror = win.preview()->mirrorSrcDir();
        for (int i = 0; i < parts.size(); ++i) {
            SyncTexRunner tex;
            QSignalSpy forward(&tex, &SyncTexRunner::forwardReady), inverse(&tex, &SyncTexRunner::inverseReady);
            tex.forwardSearch(dir.path(), mirror, pdf, parts[i], i + 1, 0);
            QTRY_COMPARE(forward.size(), 1);
            const auto f = forward.first().first().value<SyncTexForwardResult>();
            QVERIFY2(f.ok, qPrintable(parts[i] + ": " + f.error));
            tex.inverseSearch(dir.path(), mirror, pdf, 1, f.pdfPointRect.center().x(), f.pdfPointRect.center().y());
            QTRY_COMPARE(inverse.size(), 1);
            const auto r = inverse.first().first().value<SyncTexInverseResult>();
            QVERIFY2(r.ok, qPrintable(r.error));
            QCOMPARE(QFileInfo(r.absSourcePath).canonicalFilePath(), QFileInfo(parts[i]).canonicalFilePath());
            QCOMPARE(r.line1Based, i + 1);
        }
        // Un errore nel file comune porta al file del progetto, non alla copia privata.
        for (const QString &part : parts) {
            const QString other = part == parts[0] ? parts[1] : parts[0];
            QVERIFY(writeFile(other, "Testo.\n"));
            QVERIFY(writeFile(part, "Testo.\n\\comandoInesistente\n"));
            const double before = win.lastResult().finishedAt;
            win.editor()->insertAt("% modifica\n", 2, 0);
            win.preview()->requestDraftNow();
            QTRY_VERIFY_WITH_TIMEOUT(win.lastResult().finishedAt > before && !win.lastResult().ok, 30000);
            auto *latex = win.findChild<LatexCoordinator *>();
            QSignalSpy opened(latex, &LatexCoordinator::openLocationRequested);
            latex->handleErrorLinkClicked();
            QCOMPARE(opened.size(), 1);
            QCOMPARE(QFileInfo(opened.first().at(0).toString()).canonicalFilePath(), QFileInfo(part).canonicalFilePath());
            QCOMPARE(opened.first().at(1).toInt(), 2);
            win.openFile(main, true, false);
            QTRY_VERIFY(win.fileLoaded() && win.editor()->text().contains("documentclass"));
        }
    }

    void previewsMoveBetweenPaneTabAndWindow()
    {
        QTemporaryDir dir;
        const QString tex = dir.filePath("main.tex"), md = dir.filePath("note.md"), txt = dir.filePath("a.txt");
        QVERIFY(writeFile(tex, simpleDoc) && writeFile(md, "# Titolo\n\nTesto.\n") && writeFile(txt, "ciao\n"));
        MainWindow win;
        win.openFolder(dir.path(), true);
        openTex(win, tex);
        auto *pane = win.findChild<PdfPreviewPane *>();
        auto *tabs = win.findChild<EditorTabStrip *>();
        const auto button = [](QWidget *owner, const QString &name) -> QAbstractButton * {
            for (auto *b : owner->findChildren<QAbstractButton *>())
                if (b->accessibleName() == name)
                    return b;
            return nullptr;
        };
        const auto open = [&](const QString &path) {
            win.openFile(path, true, false);
            // Su macOS la cartella temporanea sta dietro un collegamento (/var → /private/var).
            const QString real = QFileInfo(path).canonicalFilePath();
            return QTest::qWaitFor([&] {
                return win.editor() && win.fileLoaded() && QFileInfo(win.activeTab()->filePath).canonicalFilePath() == real;
            });
        };
        QTRY_VERIFY_WITH_TIMEOUT(win.pdfView()->hasDocument() && pane->isVisible(), 30000);
        auto *asTab = button(pane, "Anteprima PDF come scheda"), *detach = button(pane, "Finestra separata anteprima PDF");
        QVERIFY(asTab && detach);

        // Affiancata → scheda: visibile, F5 compila anche da lì, il testo resta raggiungibile.
        const int docs = win.tabCount();
        asTab->click();
        QTRY_COMPARE(tabs->currentWidget(), static_cast<QWidget *>(pane));
        QVERIFY(pane->isVisible());
        const double before = win.lastResult().finishedAt;
        QTest::keyClick(&win, Qt::Key_F5);
        QTRY_VERIFY_WITH_TIMEOUT(win.lastResult().finishedAt > before, 60000);
        QCOMPARE(win.lastResult().kind, CompileResult::Full);
        // Passando ad altri file la scheda resta, e l'editore non sparisce mai.
        for (const QString &path : {txt, md, tex}) {
            QVERIFY2(open(path), qPrintable(path));
            QVERIFY2(win.editor()->isVisible(), qPrintable(path));
            QVERIFY(tabs->indexOf(pane) >= 0);
        }
        // La × della scheda chiude solo l'anteprima; riaprendola torna affiancata.
        win.closeTab(tabs->indexOf(pane));
        QVERIFY(tabs->indexOf(pane) < 0 && !pane->isVisible());
        QCOMPARE(win.editor()->isVisible(), true);
        auto *pdf = win.findChild<PdfCoordinator *>();
        pdf->setPreviewShownByUser(true);
        QTRY_VERIFY(pane->isVisible() && win.editor()->isVisible());
        QVERIFY(!asTab->isChecked());

        // Finestra separata: chiuderla riaggancia l'anteprima.
        detach->click();
        QTRY_VERIFY(pane->isVisible() && pane->window() != &win);
        QPointer<QWidget> window = pane->window();
        QVERIFY(open(txt));
        QTRY_VERIFY(!pane->isVisible());
        QVERIFY(open(tex));
        QTRY_VERIFY(pane->isVisible() && pane->window() == window);
        // Dalla finestra separata direttamente alla scheda.
        asTab->click();
        QTRY_COMPARE(tabs->currentWidget(), static_cast<QWidget *>(pane));
        QVERIFY(!window->isVisible() && !detach->isChecked());
        detach->click();
        QTRY_VERIFY(pane->window() == window && window->isVisible() && tabs->indexOf(pane) < 0);
        window->close();
        QTRY_VERIFY(pane->window() == &win && pane->isVisible());
        QVERIFY(!detach->isChecked());

        // Markdown come scheda, con il PDF affiancato al documento LaTeX.
        QVERIFY(open(md));
        auto *mdPane = win.findChild<MarkdownPreviewPane *>();
        QTRY_VERIFY(mdPane && mdPane->isVisible());
        button(mdPane, "Anteprima Markdown come scheda")->click();
        QTRY_COMPARE(tabs->currentWidget(), static_cast<QWidget *>(mdPane));
        QVERIFY(open(tex));
        QTRY_VERIFY(pane->isVisible() && pane->window() == &win);
        win.closeTab(tabs->indexOf(mdPane));
        QVERIFY(tabs->indexOf(mdPane) < 0);
        QCOMPARE(tabs->count(), docs + 2);

        // Chiudere Lesto con la finestra separata aperta non la lascia orfana.
        detach->click();
        QTRY_VERIFY(window->isVisible());
        QVERIFY(win.close());
        QVERIFY(!window || !window->isVisible());
    }

    // Chiudere con l'anteprima in scheda o in finestra separata toccava pannelli già distrutti.
    void closingReleasesPreviewWhereverItIs()
    {
        QTemporaryDir dir;
        const QString tex = dir.filePath("main.tex");
        QVERIFY(writeFile(tex, simpleDoc));
        for (const char *place : {"scheda", "finestra"}) {
            auto win = std::make_unique<MainWindow>();
            win->openFolder(dir.path(), true);
            openTex(*win, tex);
            QPointer<PdfPreviewPane> pane = win->findChild<PdfPreviewPane *>();
            QTRY_VERIFY_WITH_TIMEOUT(win->pdfView()->hasDocument() && pane->isVisible(), 30000);
            auto *pdf = win->findChild<PdfCoordinator *>();
            const bool detached = qstrcmp(place, "finestra") == 0;
            if (detached)
                pdf->setPdfDetached(true);
            else
                pdf->setPdfAsTab(true);
            QTRY_VERIFY(pane->isVisible());
            QPointer<QWidget> window = detached ? pane->window() : nullptr;
            QVERIFY(win->close());
            win.reset();
            QVERIFY2(!pane && !window, place);
        }
    }

    void sidebarButtonFollowsState()
    {
        QTemporaryDir dir;
        QVERIFY(writeFile(dir.filePath("a.txt"), "ciao\n"));
        MainWindow win;
        win.openFolder(dir.path(), true);
        openTex(win, dir.filePath("a.txt"));
        QAbstractButton *button = nullptr;
        for (auto *b : win.findChildren<QAbstractButton *>())
            if (b->accessibleName() == "Mostra / nascondi barra laterale")
                button = b;
        QVERIFY(button);
        for (int i = 0; i < 2; ++i) {
            const bool shown = win.sidebarVisible();
            QCOMPARE(button->isChecked(), shown);
            QTest::keyClick(&win, Qt::Key_B, Qt::ControlModifier);
            QCOMPARE(win.sidebarVisible(), !shown);
            QCOMPARE(button->isChecked(), !shown);
        }
        button->click();
        QCOMPARE(win.sidebarVisible(), button->isChecked());
    }

    void doubleClickOnTabBarOpensOneTab()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("a.txt");
        QVERIFY(writeFile(path, "ciao\n"));
        MainWindow win;
        openTex(win, path);
        auto *bar = win.findChild<QTabBar *>();
        QVERIFY(bar);
        QWidget *strip = bar->parentWidget();
        const int before = win.tabCount();
        const QPoint empty(strip->width() - 20, bar->height() / 2);
        QWidget *target = strip->childAt(empty) ? strip->childAt(empty) : strip;
        QTest::mouseDClick(target, Qt::LeftButton, Qt::NoModifier, target->mapFrom(strip, empty));
        QCOMPARE(win.tabCount(), before + 1);
    }

    void savePdfAsksBeforeReplacingForeignFile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex"), out = dir.filePath("main.pdf");
        QVERIFY(writeFile(path, simpleDoc));
        QVERIFY(writeFile(out, "%PDF di un'altra persona"));
        MainWindow win;
        openTex(win, path);
        QTRY_VERIFY_WITH_TIMEOUT(win.lastResult().ok, 30000);
        auto *latex = win.findChild<LatexCoordinator *>();
        QVERIFY(latex);
        int asked = 0;
        bool answer = false;
        latex->setReplaceQuestion([&](const QString &) { ++asked; return answer; });
        const auto content = [&] { QFile f(out); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); };
        latex->savePdfBesideSource();
        QTest::qWait(300);
        QCOMPARE(asked, 1);
        QCOMPARE(content(), QByteArray("%PDF di un'altra persona"));
        answer = true;
        latex->savePdfBesideSource();
        QTRY_VERIFY_WITH_TIMEOUT(content().startsWith("%PDF-1"), 60000);
        QCOMPARE(asked, 2);
        // Il file ora è di Lesto: i salvataggi successivi non chiedono più.
        QTRY_VERIFY(win.preview()->state() == PreviewController::State::Idle);
        QFile::remove(out);
        latex->savePdfBesideSource();
        QTRY_VERIFY_WITH_TIMEOUT(content().startsWith("%PDF-1"), 60000);
        latex->savePdfBesideSource();
        QTest::qWait(200);
        QCOMPARE(asked, 2);
    }

    void pdfClickLandsOnWord_data()
    {
        QTest::addColumn<QString>("word");   // parola cliccata nel PDF
        QTest::addColumn<int>("occurrence"); // quale, contando nella pagina
        QTest::addColumn<QString>("marker"); // testo del sorgente che comincia dove deve andare il cursore
        QTest::newRow("prima parola") << "supponiamo" << 0 << "Supponiamo che";
        QTest::newRow("legatura") << "finitezza" << 0 << "finitezza conta";
        QTest::newRow("accento") << "perche" << 0 << "perché la";
        QTest::newRow("ripetuta, prima") << "riga" << 0 << "riga del paragrafo";
        QTest::newRow("ripetuta, seconda") << "riga" << 1 << "riga con";
        QTest::newRow("ripetuta sulla stessa riga") << "uno" << 1 << "uno tre";
        QTest::newRow("dentro un comando") << "appartenente" << 0 << "appartenente} al";
        QTest::newRow("sezione") << "regolari" << 0 << "regolari}\\label";
        QTest::newRow("equazione") << "mathrm" << 0 << "mathrm + 1";
        QTest::newRow("altro file") << "capitolo" << 0 << "capitolo separato";
    }

    void pdfClickLandsOnWord()
    {
        QFETCH(QString, word);
        QFETCH(int, occurrence);
        QFETCH(QString, marker);
        if (!SyncTexRunner::isAvailable())
            QSKIP("synctex non installato");
        const QByteArray body =
            "\\section{Linguaggi regolari}\\label{sec:reg}\n"
            "Supponiamo che $L_{PAL}$ sia regolare, perché la finitezza conta e % riga commentata\n"
            "questa è la seconda riga del paragrafo con altre parole molto lunghe,\n"
            "che continua nella terza riga con \\textbf{appartenente} al linguaggio.\n\n"
            "Due uno due uno tre.\n\\begin{equation}\n  x = \\mathit{mathrm + 1}\n\\end{equation}\n";
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex");
        QVERIFY(writeFile(dir.filePath("cap.tex"), "Un capitolo separato.\n"));
        QVERIFY(writeFile(path, "\\documentclass{article}\n\\usepackage[T1]{fontenc}\n\\IfFileExists{lmodern.sty}{\\usepackage{lmodern}}{}\n\\begin{document}\n" + body +
                                    "\\input{cap}\n\\end{document}\n"));
        MainWindow win;
        win.openFolder(dir.path(), true);
        openTex(win, path);
        PdfView *view = win.pdfView();
        QTRY_VERIFY_WITH_TIMEOUT(view->hasDocument(), 30000);
        // Testo aggiunto dopo la compilazione: le righe di SyncTeX sono vecchie, la parola si trova lo stesso.
        win.editor()->insertAt("% una\n% due\n% tre\n% quattro\n% cinque\n", 3, 0);
        const QString edited = win.editor()->text();

        QPdfDocument pdf;
        QCOMPARE(pdf.load(win.lastResult().pdfPath), QPdfDocument::Error::None);
        const QString text = pdf.getAllText(0).text();
        QRectF box;
        int seen = 0;
        for (const auto &w : SyncTexRunner::pdfWords(text)) {
            if (SyncTexRunner::plainWord(text.mid(w.first, w.second)) == word && seen++ == occurrence)
                box = pdf.getSelectionAtIndex(0, w.first, w.second).boundingRectangle();
        }
        QVERIFY2(!box.isNull(), qPrintable(text));
        const double scale = view->zoomFactor() * 96.0 / 72.0;
        const double left = qMax(12.0, (view->viewport()->width() - pdf.pagePointSize(0).width() * scale) / 2);
        const QPoint page = (box.center() * scale + QPointF(left, 12)).toPoint();
        view->verticalScrollBar()->setValue(page.y() - view->viewport()->height() / 2);
        const QPoint pos = page - QPoint(view->horizontalScrollBar()->value(), view->verticalScrollBar()->value());
        QVERIFY(view->viewport()->rect().contains(pos));

        // Trascinare non è cliccare.
        QSignalSpy clicked(view, &PdfView::syncTexClicked);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, pos + QPoint(0, 60));
        QTest::qWait(60);
        QCOMPARE(clicked.size(), 0);

        QElapsedTimer timer;
        timer.start();
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
        const bool other = word == "capitolo";
        const auto landed = [&] {
            LatexEditor *ed = win.editor();
            if (!ed || (other && !ed->text().startsWith("Un capitolo")))
                return false;
            int line, col;
            ed->getCursorPosition(&line, &col);
            return ed->text(line).mid(col).startsWith(marker);
        };
        const bool ok = QTest::qWaitFor(landed, 5000);
        int line, col;
        win.editor()->getCursorPosition(&line, &col);
        QVERIFY2(ok, qPrintable(QString("cursore a %1:%2 «%3»").arg(line + 1).arg(col).arg(win.editor()->text(line))));
        qInfo("dal clic al cursore: %lld ms", timer.elapsed());
        if (!other)
            QCOMPARE(win.editor()->text(), edited);
        QVERIFY(win.editor()->hasFocus() || !win.isActiveWindow());
    }

    void locateWordIgnoresUnrelatedMatches()
    {
        const QString src = "Teorema di prova.\n\n\n\n\n\n\n\nAltro testo qui.\n";
        // Numero di pagina, o parola uguale ma lontana e in un altro contesto: resta la riga di SyncTeX.
        QCOMPARE(SyncTexRunner::locateWord(src, 9, {"1", {"qui", "testo"}, {}}), -1);
        QCOMPARE(SyncTexRunner::locateWord(src, 9, {"prova", {"pippo"}, {"pluto"}}), -1);
        QCOMPARE(SyncTexRunner::locateWord(src, 9, {}), -1);
        QCOMPARE(SyncTexRunner::locateWord("che $L_{PAL}$ sia", 1, {"lpal", {"che"}, {"sia"}}), 5);
        QCOMPARE(SyncTexRunner::locateWord("la citt\\`a \\`e bella", 1, {"citta", {"la"}, {"e"}}), 3);
    }

    void findAndReplace()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex");
        QVERIFY(writeFile(path, "uno due uno\n"));
        MainWindow win;
        openTex(win, path);
        QTest::keyClick(win.editor(), Qt::Key_H, Qt::ControlModifier);
        auto *bar = win.findReplaceBar();
        QVERIFY(bar && bar->replaceInput()->isVisible());
        QTest::keyClicks(bar->findInput(), "uno");
        QTRY_COMPARE(bar->totalMatchCount(), 2);
        QTest::keyClicks(bar->replaceInput(), "tre");
        QTest::keyClick(bar->replaceInput(), Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(win.editor()->text(), QString("tre due tre\n"));
    }

    void accentedInput()
    {
        LatexEditor ed;
        prepare(ed);
        const QString word = "perché";
        for (QChar c : word) {
            // keyClicks di QtTest gestisce soltanto ASCII. Consegna il testo del tasto Qt.
            QKeyEvent press(QEvent::KeyPress, c.toUpper().unicode(), Qt::NoModifier, QString(c));
            QApplication::sendEvent(&ed, &press);
            QKeyEvent release(QEvent::KeyRelease, press.key(), Qt::NoModifier, QString(c));
            QApplication::sendEvent(&ed, &release);
        }
        QCOMPARE(ed.utf8Text(), word.toUtf8());
    }

    void pasteFromPdf()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("appunti.pdf");
        {
            QPdfWriter pdf(path);
            QPainter p(&pdf);
            p.drawText(100, 400, "Città e caffè");
        }
        QPdfDocument pdf;
        QCOMPARE(pdf.load(path), QPdfDocument::Error::None);
        const auto selection = pdf.getAllText(0);
        const QString source = selection.text().trimmed();
        QCOMPARE(source, QString("Città e caffè"));
        PdfView view;
        view.resize(600, 800);
        view.setTextSelectionEnabled(true);
        view.show();
        view.showRevision(path, 1, 0);
        QTRY_VERIFY(view.hasDocument());
        view.setFitWidth();
        const double scale = view.zoomFactor() * 96.0 / 72.0;
        const double left = qMax(12.0, (view.viewport()->width() - pdf.pagePointSize(0).width() * scale) / 2);
        const QRectF box = selection.boundingRectangle();
        const auto screen = [&](double x) {
            return QPointF(left + x * scale, 12 + box.center().y() * scale).toPoint();
        };
        QApplication::clipboard()->clear();
        QTest::mousePress(view.viewport(), Qt::LeftButton, {}, screen(box.left() - 3));
        QTest::mouseMove(view.viewport(), screen(box.right() + 3));
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, {}, screen(box.right() + 3));
        QTRY_VERIFY(view.hasSelection());
        QTest::keyClick(&view, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), source);
        LatexEditor ed;
        prepare(ed, "Prima ", " dopo");
        QTest::keyClick(&ed, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(ed.text(), "Prima " + source + " dopo");
        QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString("Prima  dopo"));
    }

    void pasteImage()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex");
        QVERIFY(writeFile(path, simpleDoc));
        MainWindow win;
        openTex(win, path);
        win.editor()->setCursorPosition(2, 0);
        QImage img(8, 8, QImage::Format_RGB32);
        img.fill(Qt::blue);
        QApplication::clipboard()->setImage(img);
        QTest::keyClick(win.editor(), Qt::Key_V, Qt::ControlModifier);
        QVERIFY(win.editor()->text().contains("\\includegraphics"));
        QVERIFY(win.editor()->text().contains("\\usepackage{graphicx}"));
        QTest::keyClick(win.editor(), Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(win.editor()->utf8Text(), simpleDoc);
    }

    void highlightEnvironment()
    {
        LatexEditor ed;
        const QString prefix = "città \\begin{";
        prepare(ed, prefix, "quote}\nx\n\\end{quote}");
        QTest::keyClick(&ed, Qt::Key_Right);
        QTRY_COMPARE(ed.highlightedEnvironment().first, prefix.toUtf8().size());
        QCOMPARE(ed.highlightedEnvironment().second, ed.utf8Text().lastIndexOf("quote"));
        QTest::keyClick(&ed, Qt::Key_Down);
        QTRY_COMPARE(ed.highlightedEnvironment().first, -1);
    }

    void documentOutline()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex");
        QVERIFY(writeFile(path, "\\section{Città}\n% \\section{Nascosta}\n\\subsection{Perché}\n"));
        MainWindow win;
        openTex(win, path);
        win.showSidebarView(MainWindow::SidebarView::Outline);
        auto *panel = win.findChild<OutlinePanel *>();
        QVERIFY(panel && panel->isVisible());
        auto *tree = panel->tree();
        QTRY_COMPARE(tree->topLevelItemCount(), 1);
        auto *section = tree->topLevelItem(0);
        QCOMPARE(section->text(0), QString("Città"));
        QCOMPARE(section->childCount(), 1);
        auto *sub = section->child(0);
        QCOMPARE(sub->text(0), QString("Perché"));
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualItemRect(sub).center());
        int line, col;
        win.editor()->getCursorPosition(&line, &col);
        QCOMPARE(line, 2);
    }

    void wordCount()
    {
        QCOMPARE(LatexContext::countWords("").words, 0);
        const auto count = LatexContext::countWords("L'acqua perché l’estate $x$ % altre parole");
        QCOMPARE(count.words, 3);
        QCOMPARE(count.formulas, 1);
        QTemporaryDir dir;
        const QString path = dir.filePath("main.tex");
        QVERIFY(writeFile(path, simpleDoc));
        MainWindow win;
        openTex(win, path);
        win.editor()->setSelection(2, 0, 2, 9);
        QAction *countAction = nullptr;
        for (auto *action : win.findChildren<QAction *>())
            if (action->text() == "Conta le parole")
                countAction = action;
        QVERIFY(countAction);
        countAction->trigger();
        QVERIFY(win.statusBar()->currentMessage().contains("Selezione: 2 parole"));
    }

    void outlineLiteral()
    {
        const auto headings = LatexContext::headings("\\section{Reale}\n\\begin{verbatim}\n"
                                                     "\\section{Esempio}\n\\end{verbatim}");
        QCOMPARE(headings.size(), 1);
        QCOMPARE(headings.first().title, QString("Reale"));
    }

    void emptyFile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("vuoto.tex");
        QVERIFY(writeFile(path, {}));
        MainWindow win;
        openTex(win, path);
        win.showSidebarView(MainWindow::SidebarView::Outline);
        auto *panel = win.findChild<OutlinePanel *>();
        QVERIFY(panel && panel->isVisible());
        QCOMPARE(panel->tree()->topLevelItemCount(), 0);
        QTest::keyClicks(win.editor(), "$");
        QCOMPARE(win.editor()->text(), QString("$$"));
        QTest::keyClick(win.editor(), Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(win.editor()->text(), QString());
    }

    void multilineFormulaCount()
    {
        QCOMPARE(LatexContext::countWords("Prima $$x\n+y$$ dopo").formulas, 1);
    }

    void spelling()
    {
        auto &service = SpellService::instance();
        if (!service.available("it"))
            QSKIP("Hunspell o dizionario italiano non disponibile");
        LatexEditor ed;
        prepare(ed, "\\usepackage[italian]{babel}\nperché ");
        ed.spelling()->setEnabled(true);
        QTest::keyClicks(&ed, "parolazzq ");
        const int pos = ed.utf8Text().indexOf("parolazzq");
        const auto marked = [&](int at) {
            return ed.SendScintilla(ed.SCI_INDICATORVALUEAT, SpellMarker::kIndicator, at) != 0;
        };
        QTRY_VERIFY(marked(pos));
        QVERIFY(!marked(ed.utf8Text().indexOf("perch")));
        QMenu *menu = spellingMenu(ed, pos);
        QVERIFY(menu);
        QAction *add = nullptr;
        for (auto *action : menu->actions())
            if (action->text().contains("Aggiungi") && action->text().contains("parolazzq"))
                add = action;
        QVERIFY(add);
        add->trigger();
        menu->close();
        QTRY_VERIFY(!marked(pos));
    }

    void spellingSuggestion()
    {
        if (!SpellService::instance().available("it"))
            QSKIP("Hunspell o dizionario italiano non disponibile");
        LatexEditor ed;
        prepare(ed, "\\usepackage[italian]{babel}\n");
        ed.spelling()->setEnabled(true);
        QTest::keyClicks(&ed, "gartto ");
        const int pos = ed.utf8Text().indexOf("gartto");
        QTRY_COMPARE(ed.spelling()->misspelledAt(pos), QString("gartto"));
        QMenu *menu = spellingMenu(ed, pos);
        QVERIFY(menu);
        const auto suggestions = [&] {
            for (auto *action : menu->actions())
                if (action->text() == "gatto")
                    return action;
            return static_cast<QAction *>(nullptr);
        };
        QTRY_VERIFY(suggestions());
        suggestions()->trigger();
        menu->close();
        QCOMPARE(ed.text(1), QString("gatto "));
        QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed.text(1), QString("gartto "));
    }

    void dollarContexts_data()
    {
        QTest::addColumn<QString>("left");
        QTest::addColumn<QString>("right");
        QTest::addColumn<QString>("keys");
        QTest::addColumn<QString>("result");
        for (const QString &env : QStringList{"verbatim", "lstlisting"}) {
            const QString a = "\\begin{" + env + "}\n", b = "\n\\end{" + env + "}";
            QTest::newRow(qPrintable(env)) << a << b << "$" << a + "$" + b;
        }
        QTest::newRow("commento") << "x % " << "" << "$" << "x % $";
        QTest::newRow("escape") << "costo \\" << "" << "$" << "costo \\$";
        QTest::newRow("display") << "" << "" << "$$x$$" << "$$x$$";
        QTest::newRow("davanti-a-testo") << "" << "testo" << "$" << "$testo";
    }

    void dollarContexts()
    {
        QFETCH(QString, left);
        QFETCH(QString, right);
        QFETCH(QString, keys);
        QFETCH(QString, result);
        LatexEditor ed;
        prepare(ed, left, right);
        QTest::keyClicks(&ed, keys);
        QCOMPARE(ed.text(), result);
    }

    void nestedList()
    {
        const QString left = "\\begin{itemize}\n  \\item fuori\n  \\begin{description}\n    \\item[Termine] primo";
        const QString right = " secondo\n  \\end{description}\n\\end{itemize}";
        LatexEditor ed;
        prepare(ed, left, right);
        QTest::keyClick(&ed, Qt::Key_Return);
        QCOMPARE(ed.text(), left + "\n    \\item[] " + right.mid(1));
        QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed.text(), left + right);
    }

    void listPopup()
    {
        LatexEditor ed;
        prepare(ed, "\\begin{enumerate}\n  \\item ", "\n\\end{enumerate}");
        QTest::keyClicks(&ed, "\\alp");
        QVERIFY(!ed.completionItems().isEmpty());
        const QString before = ed.text();
        QTest::keyClick(&ed, Qt::Key_Return);
        QCOMPARE(ed.text(), QString("\\begin{enumerate}\n  \\item \\alp\n  \\item \n\\end{enumerate}"));
        QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed.text(), before);
    }

    void nestedRename()
    {
        LatexEditor ed;
        prepare(ed, "è \\begin{center}\n  \\begin{center}\nx\n  \\end{center}\n\\end{center}");
        ed.setSelection(0, 9, 0, 15);
        const auto original = ed.text();
        QTest::keyClicks(&ed, "q");
        QCOMPARE(ed.text(), QString("è \\begin{q}\n  \\begin{center}\nx\n  \\end{center}\n\\end{q}"));
        QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed.text(), original);
    }

    void completeRename()
    {
        LatexEditor ed;
        prepare(ed, "\\begin{center}\nx\n\\end{center}");
        ed.setSelection(0, 7, 0, 13);
        QTest::keyClicks(&ed, "equa");
        QCOMPARE(ed.completionItems().value(0), QString("equation"));
        const auto before = ed.text();
        QTest::keyClick(&ed, Qt::Key_Tab);
        QCOMPARE(ed.text(), QString("\\begin{equation}\nx\n\\end{equation}"));
        QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed.text(), before);
    }

    void imageInChapter()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("cap.tex");
        QVERIFY(writeFile(dir.filePath("main.tex"), "\\documentclass{article}\n\\begin{document}\n"
                          "\\input{cap}\n\\end{document}\n"));
        QVERIFY(writeFile(path, "Una figura.\n"));
        MainWindow win;
        win.openFolder(dir.path(), true);
        openTex(win, path);
        QCOMPARE(win.currentLatexMainRelPath(), QString("main.tex"));
        win.editor()->setCursorPosition(1, 0);
        QImage img(8, 8, QImage::Format_RGB32);
        img.fill(Qt::blue);
        QApplication::clipboard()->setImage(img);
        QTest::keyClick(win.editor(), Qt::Key_V, Qt::ControlModifier);
        QVERIFY(win.editor()->text().contains("\\includegraphics"));
        QTest::keyClick(win.editor(), Qt::Key_F5);
        QTRY_VERIFY_WITH_TIMEOUT(win.lastResult().kind == CompileResult::Full &&
                                 win.lastResult().rev == win.editor()->revision(), 30000);
        QVERIFY2(win.lastResult().ok, qPrintable(win.errorText()));
    }

    void emptyStyleToggle()
    {
        LatexEditor ed;
        prepare(ed);
        QTest::keyClick(&ed, Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString("\\textbf{}"));
        QTest::keyClick(&ed, Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString());
        QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString("\\textbf{}"));
    }

    void adjacentStyles()
    {
        LatexEditor ed;
        const QString original = "\\textbf{uno} e \\emph{due}";
        prepare(ed, original);
        ed.selectAll();
        QTest::keyClick(&ed, Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(ed.text(), "\\textbf{" + original + "}");
    }

    void mixedClipboard()
    {
        LatexEditor ed;
        prepare(ed);
        auto *mime = new QMimeData;
        mime->setText("città");
        QImage image(8, 8, QImage::Format_RGB32);
        image.fill(Qt::blue);
        mime->setImageData(image);
        QApplication::clipboard()->setMimeData(mime);
        QTest::keyClick(&ed, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString("città"));
        QTest::keyClick(&ed, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString());
    }

    void latency() { measureLatexPaint(); }

};

int main(int argc, char **argv)
{
    QTemporaryDir home;
    if (!home.isValid())
        return 1;
    qputenv("XDG_CONFIG_HOME", home.filePath("config").toUtf8());
    qputenv("XDG_DATA_HOME", home.filePath("data").toUtf8());
    qputenv("XDG_CACHE_HOME", home.filePath("cache").toUtf8());
    qputenv("XDG_STATE_HOME", home.filePath("state").toUtf8());
    QApplication app(argc, argv);
    app.setOrganizationName("LestoParityTest");
    app.setApplicationName("LestoParityTest");
    OverleafParityTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "overleaf_parity_tests.moc"
