// Scrittura LaTeX senza disturbi: il PDF non cambia dimensione mentre si digita,
// si ricompila solo su richiesta, il pannello si restringe/nasconde liberamente e
// le formule di informatica teorica si inseriscono dai suggerimenti.

#include "FormulaLibrary.h"
#include "LatexEditor.h"
#include "MainWindow.h"
#include "PdfView.h"
#include "PreviewController.h"

#include <QNativeGestureEvent>
#include <QPageSize>
#include <QPdfWriter>
#include <QSignalSpy>
#include <QWheelEvent>
#include <QApplication>
#include <QAction>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLineEdit>
#include <QPainter>
#include <QPdfDocument>
#include <QProcess>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <limits>

namespace {

QByteArray sampleTex(int lines)
{
    QByteArray t = "\\documentclass{article}\n\\usepackage{amsmath,amssymb}\n\\begin{document}\n";
    for (int i = 0; i < lines; ++i)
        t += "Riga di prova numero " + QByteArray::number(i) + ".\n\n";
    return t + "\\end{document}\n";
}

QString writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly))
        f.write(data);
    return path;
}

// Registra ogni ridimensionamento ricevuto da un widget.
class ResizeSpy : public QObject {
public:
    explicit ResizeSpy(QWidget *w) { w->installEventFilter(this); }
    int count = 0;
    QSet<int> widths;

protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() == QEvent::Resize) {
            ++count;
            widths.insert(static_cast<QWidget *>(o)->width());
        }
        return QObject::eventFilter(o, e);
    }
};

} // namespace

class LatexWritingTests : public QObject {
    Q_OBJECT

private slots:
    // La barra sopra il PDF cambia testo a ogni tasto: non deve mai spostare il divisore.
    void typingLiveNeverResizesPdf()
    {
        QTemporaryDir dir;
        const QString path = writeFile(dir.filePath("doc.tex"), sampleTex(12));
        MainWindow win;
        win.resize(1000, 700);
        win.show();
        win.openFile(path, true);
        win.preview()->setMode(PreviewController::Mode::Live);
        QTRY_VERIFY_WITH_TIMEOUT(win.pdfView()->hasDocument(), 30000);
        QTest::qWait(300);

        // Divisore spostato a destra dall'utente: anteprima stretta.
        QWidget *pane = win.pdfView()->parentWidget();
        auto *split = qobject_cast<QSplitter *>(pane->parentWidget());
        QVERIFY(split);
        QList<int> sizes = split->sizes();
        const int idx = split->indexOf(pane);
        const int total = sizes[0] + sizes[idx];
        sizes[idx] = 260;
        sizes[0] = total - 260;
        split->setSizes(sizes);
        QTest::qWait(300);

        ResizeSpy spy(win.pdfView());
        const int w0 = win.pdfView()->width();
        LatexEditor *ed = win.editor();
        ed->setCursorPosition(4, 0);
        for (int i = 0; i < 6; ++i) {
            QTest::keyClicks(ed, "parola ");
            QTest::qWait(350);
        }
        qInfo() << "larghezza iniziale" << w0 << "larghezze viste" << spy.widths << "ridimensionamenti" << spy.count;
        QCOMPARE(spy.count, 0);
    }

    // Pagina alta quasi quanto la vista: la barra verticale non deve innescare un ciclo di zoom.
    void fitWidthNeverOscillates()
    {
        QTemporaryDir dir;
        const QString path = writeFile(dir.filePath("doc.tex"), sampleTex(3));
        MainWindow win;
        win.resize(1200, 800);
        win.show();
        win.openFile(path, true);
        QTRY_VERIFY_WITH_TIMEOUT(win.pdfView()->hasDocument(), 30000);
        PdfView *pdf = win.pdfView();
        QWidget *home = pdf->parentWidget();
        int worst = 0, worstH = 0;
        for (int h = 560; h <= 700; h += 2) {
            pdf->setParent(nullptr);
            pdf->resize(480, h);
            pdf->show();
            QTest::qWait(5);
            ResizeSpy spy(pdf->viewport());
            QTest::qWait(12);
            if (spy.count > worst) {
                worst = spy.count;
                worstH = h;
            }
        }
        qInfo() << "ridimensionamenti spontanei a vista ferma:" << worst << "altezza" << worstH;
        pdf->setParent(home); // la finestra lo usa ancora: lo distrugge lei
        QCOMPARE(worst, 0);
    }

    // Predefinito: scrivere, salvare e cambiare scheda non ricompila mai; F5 sì.
    void manualModeCompilesOnlyOnRequest()
    {
        QTemporaryDir dir;
        const QString path = writeFile(dir.filePath("doc.tex"), sampleTex(4));
        const QString other = writeFile(dir.filePath("note.txt"), "appunti\n");
        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QCOMPARE(win.preview()->mode(), PreviewController::Mode::Manual);
        win.openFile(path, true);
        QTRY_VERIFY_WITH_TIMEOUT(win.pdfView()->hasDocument(), 30000); // un PDF iniziale all'apertura
        QTRY_COMPARE(win.statusText(), QString("● PDF aggiornato"));
        const int jobs = win.preview()->startedJobs();
        const quint64 shown = win.pdfView()->displayedRevision();

        win.editor()->setCursorPosition(4, 0);
        QTest::keyClicks(win.editor(), "testo nuovo ");
        QTest::qWait(800);
        QTest::keyClick(win.editor(), Qt::Key_S, Qt::ControlModifier);
        QTest::qWait(400);
        const int tab = win.activeTabIndex();
        win.openFile(other, true);
        QTest::qWait(300);
        win.openFile(path, true);
        QCOMPARE(win.activeTabIndex(), tab);
        QTest::qWait(500);
        QCOMPARE(win.preview()->startedJobs(), jobs);
        QCOMPARE(win.pdfView()->displayedRevision(), shown);
        QCOMPARE(win.statusText(), QString("● Da ricompilare (F5)"));

        win.editor()->setFocus();
        QElapsedTimer t;
        t.start();
        QTest::keyClick(win.editor(), Qt::Key_F5);
        QTRY_VERIFY_WITH_TIMEOUT(win.pdfView()->displayedRevision() > shown, 30000);
        qInfo() << "Ricompila (F5):" << t.elapsed() << "ms";
        QTRY_COMPARE(win.statusText(), QString("● PDF aggiornato"));
        QCOMPARE(win.preview()->startedJobs(), jobs + 1);
    }

    // Il pannello si stringe a piacere, si nasconde trascinandolo al bordo e la scelta resta.
    void previewPaneHidesShrinksAndRemembers()
    {
        QTemporaryDir dir;
        const QString path = writeFile(dir.filePath("doc.tex"), sampleTex(4));
        {
            MainWindow win;
            win.resize(1200, 800);
            win.show();
            win.openFile(path, true);
            QTRY_VERIFY_WITH_TIMEOUT(win.pdfView()->hasDocument(), 30000);
            QWidget *pane = win.pdfView()->parentWidget();
            auto *split = qobject_cast<QSplitter *>(pane->parentWidget());
            QSplitterHandle *h = split->handle(split->indexOf(pane));
            const auto drag = [&](int dx) {
                const QPoint c = h->rect().center();
                QTest::mousePress(h, Qt::LeftButton, {}, c);
                QTest::mouseMove(h, c + QPoint(dx, 0));
                QTest::mouseRelease(h, Qt::LeftButton, {}, c);
                QTest::qWait(60);
            };
            drag(pane->width() - 200);
            QVERIFY2(pane->isVisible() && qAbs(pane->width() - 200) < 15, qPrintable(QString::number(pane->width())));

            // Ctrl+\\ nasconde e rimostra con la stessa larghezza.
            win.editor()->setFocus();
            QTest::keyClick(win.editor(), Qt::Key_Backslash, Qt::ControlModifier);
            QVERIFY(pane->isHidden());
            QTest::keyClick(win.editor(), Qt::Key_Backslash, Qt::ControlModifier);
            QVERIFY(pane->isVisible());
            QTest::qWait(60);
            QVERIFY2(qAbs(pane->width() - 200) < 15, qPrintable(QString::number(pane->width())));

            drag(400); // oltre il bordo
            QVERIFY(pane->isHidden());
            QCOMPARE(win.viewMode(), MainWindow::ViewMode::SourceOnly);
        }
        MainWindow again;
        again.resize(1200, 800);
        again.show();
        again.openFile(path, true);
        QTest::qWait(300);
        QWidget *pane = again.pdfView()->parentWidget();
        QVERIFY(pane->isHidden());
        QTest::keyClick(again.editor(), Qt::Key_Backslash, Qt::ControlModifier);
        QVERIFY(pane->isVisible());
        QTest::qWait(60);
        QVERIFY2(qAbs(pane->width() - 200) < 15, qPrintable(QString::number(pane->width())));
    }

    void formulasFromTextAndMath()
    {
        LatexEditor ed;
        ed.resize(900, 500);
        ed.show();
        const auto typed = [&](const QByteArray &before, const QString &keys) {
            ed.setUtf8Text(before);
            ed.SendScintilla(QsciScintillaBase::SCI_GOTOPOS, (unsigned long)before.size());
            QTest::keyClicks(&ed, keys);
        };
        const auto tab = [&] { QTest::keyClick(&ed, Qt::Key_Tab); };

        // Nel testo: aggiunge i dollari; Tab scorre i campi e poi esce dalla formula.
        typed("Sia ", "\\dfa");
        QCOMPARE(ed.completionItems().value(0), QString("\\dfa"));
        tab();
        QCOMPARE(ed.text(), QString("Sia $A = (Q, \\Sigma, \\delta, q_0, F)$"));
        QTest::keyClicks(&ed, "B");
        tab();
        QTest::keyClicks(&ed, " ok");
        QCOMPARE(ed.text(), QString("Sia $B = (Q, \\Sigma, \\delta, q_0, F)$ ok"));

        // Dentro la matematica: niente dollari in più.
        typed("$", "\\ppoly");
        tab();
        QCOMPARE(ed.text(), QString("$\\mathsf{P/POLY} = \\bigcup_{k} \\mathsf{SIZE}(n^k)"));

        // Formula centrata su riga propria; richiamo per parola chiave.
        typed("", "\\savi");
        tab();
        QVERIFY2(ed.text().startsWith("\\[\n  \\mathsf{NSPACE}") && ed.text().endsWith("\n\\]\n"), qPrintable(ed.text()));
        typed("", "\\halting");
        QVERIFY(ed.completionItems().contains("\\fermata"));

        // Un dollaro spaiato in un paragrafo precedente non confonde.
        typed("costa 5$ circa\n\nSia ", "\\anbn");
        tab();
        QVERIFY2(ed.text().endsWith("Sia $\\{ 0^n 1^n \\mid n \\geq 1 \\}$"), qPrintable(ed.text()));

        // Campo finale + uscita: il testo scritto resta prima dell'uscita.
        typed("", "\\riducibilepoli");
        tab();
        QTest::keyClicks(&ed, "A");
        tab();
        QTest::keyClicks(&ed, "B");
        tab();
        QTest::keyClicks(&ed, " e");
        QCOMPARE(ed.text(), QString("$A \\leq_p B$ e"));
    }

    // \\sqrt e \\alpha dentro \\frac: i campi esterni restano raggiungibili con Tab.
    void nestedFieldsKeepOuterOnes()
    {
        LatexEditor ed;
        ed.resize(900, 500);
        ed.show();
        QTest::keyClicks(&ed, "\\frac");
        QTest::keyClick(&ed, Qt::Key_Tab);
        QCOMPARE(ed.text(), QString("$\\frac{}{}$"));
        QTest::keyClicks(&ed, "\\sqrt");
        QTest::keyClick(&ed, Qt::Key_Tab);
        QTest::keyClicks(&ed, "x");
        QTest::keyClick(&ed, Qt::Key_Tab);
        QTest::keyClicks(&ed, "+1");
        QTest::keyClick(&ed, Qt::Key_Tab);
        QTest::keyClicks(&ed, "\\alp");
        QTest::keyClick(&ed, Qt::Key_Tab);
        QTest::keyClick(&ed, Qt::Key_Tab);
        QTest::keyClicks(&ed, "!");
        QCOMPARE(ed.text(), QString("$\\frac{\\sqrt{x}+1}{\\alpha}$!"));
    }

    // Qualunque sia il modo di scriverlo (Tab, Invio, a mano), \\begin{...} riceve sempre il suo \\end.
    void environmentsAlwaysClose()
    {
        const QString want = "\\begin{equation}\n  x\n\\end{equation}\n\\end{document}\n";
        const auto result = [](const QStringList &keys, const QByteArray &before = {}) {
            LatexEditor ed;
            ed.resize(900, 500);
            ed.show();
            ed.setUtf8Text(before + "\n\\end{document}\n");
            ed.SendScintilla(QsciScintillaBase::SCI_GOTOPOS, (unsigned long)before.size());
            for (const QString &k : keys) {
                if (k == "TAB" || k == "INVIO")
                    QTest::keyClick(&ed, k == "TAB" ? Qt::Key_Tab : Qt::Key_Return);
                else
                    QTest::keyClicks(&ed, k);
            }
            return ed.text();
        };
        QCOMPARE(result({"\\begin", "TAB", "equation", "TAB", "x"}), want);
        QCOMPARE(result({"\\begin", "INVIO", "equation", "INVIO", "x"}), want);
        QCOMPARE(result({"\\begin{equation}", "INVIO", "x"}), want);
        QCOMPARE(result({"\\begin{", "equation", "INVIO", "x"}), want);
        QCOMPARE(result({"\\begin{", "equa", "TAB", "x"}), want);
        // Già chiuso: nessun secondo \\end. Annidato nello stesso ambiente: il suo \\end arriva.
        QCOMPARE(result({"INVIO", "y"}, "\\begin{center}\n\\end{center}\n\\begin{center}").count("\\end{center}"), 2);
        QCOMPARE(result({"INVIO"}, "\\end{itemize}\n\\begin{itemize}").count("\\end{itemize}"), 1);
        // Riga vuota dentro equation: è ancora matematica, niente dollari.
        QVERIFY(!result({"\\linguaggio", "TAB"}, "\\begin{equation}\n  \n  ").contains('$'));
        QVERIFY(result({"\\linguaggio", "TAB"}, "\\begin{equation}\nx\n\\end{equation}\n\n").contains('$'));
    }

    void documentMacrosAndTheorems()
    {
        LatexEditor ed;
        ed.resize(900, 500);
        ed.show();
        const QByteArray doc = "\\newtheorem{teorema}{Teorema}\n\\newcommand{\\NP}{\\mathsf{NP}}\n"
                               "\\newcommand{\\reduces}{\\leq_{p}}\n% \\newcommand{\\redspento}{x}\n"
                               "\\newcommand{\\coppia}[2]{\\langle #1, #2 \\rangle_x}\n\\begin{document}\n";
        ed.setUtf8Text(doc);
        ed.SendScintilla(QsciScintillaBase::SCI_GOTOPOS, (unsigned long)doc.size());
        QTest::keyClicks(&ed, "\\red");
        QCOMPARE(ed.completionItems().value(0), QString("\\reduces"));
        QVERIFY(!ed.completionItems().contains("\\redspento"));
        QTest::keyClick(&ed, Qt::Key_Tab);
        QVERIFY2(ed.text().endsWith("$\\reduces$"), qPrintable(ed.text()));
        QTest::keyClicks(&ed, " \\copp");
        QTest::keyClick(&ed, Qt::Key_Tab);
        QTest::keyClicks(&ed, "a");
        QTest::keyClick(&ed, Qt::Key_Tab);
        QTest::keyClicks(&ed, "b");
        QVERIFY2(ed.text().endsWith("$\\coppia{a}{b}$"), qPrintable(ed.text()));
        QTest::keyClick(&ed, Qt::Key_Return);
        QTest::keyClicks(&ed, "\\begin{teo");
        QCOMPARE(ed.completionItems().value(0), QString("teorema"));
    }

    void paletteInsertsAndUserFileReloads()
    {
        QTemporaryDir dir;
        const QString path = writeFile(dir.filePath("doc.tex"), sampleTex(2));
        QDir().mkpath(QFileInfo(FormulaLibrary::userFilePath()).absolutePath());
        writeFile(FormulaLibrary::userFilePath(), "miaformula ;; a^2 + b^2 ;; prova personale ;; pitagora\n");
        MainWindow win;
        win.resize(1200, 800);
        win.show();
        win.openFile(path, true);
        QTRY_VERIFY(win.editor() && win.editor()->text().contains("Riga"));
        win.editor()->setFocus();
        win.editor()->setCursorPosition(4, 0);
        for (const QString &query : {QString("teorema rice"), QString("pitagora")}) {
            QTest::keyClick(win.editor(), Qt::Key_M, Qt::ControlModifier);
            auto *dlg = win.findChild<QDialog *>();
            for (QDialog *d : win.findChildren<QDialog *>())
                if (d->isVisible())
                    dlg = d;
            QVERIFY(dlg && dlg->isVisible());
            auto *input = dlg->findChild<QLineEdit *>();
            QTest::keyClicks(input, query);
            QTest::keyClick(input, Qt::Key_Return);
            QVERIFY(!dlg->isVisible());
        }
        QVERIFY(win.editor()->text().contains("I_F = \\{ x \\mid \\varphi_x \\in F \\}"));
        QVERIFY(win.editor()->text().contains("$a^2 + b^2$"));
        QFile::remove(FormulaLibrary::userFilePath());
        FormulaLibrary::instance().reload();
    }

    void searchRanksOwnMatchesBeforeSection()
    {
        const auto hits = FormulaLibrary::instance().search("pila");
        QVERIFY(hits.size() > 5);
        QCOMPARE(hits.front()->trigger, QString("\\pda"));
    }

    // Solo i contorni grigi accanto al bianco diventano più scuri; colori e interni restano identici.
    void flattenOnWhiteMatchesPainter()
    {
        QImage page(64, 64, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                page.setPixel(x, y, qPremultiply(qRgba(x * 4, y * 4, (x * y) % 256, (x * 7 + y * 13) % 256)));
        QImage expected(page.size(), QImage::Format_RGB32);
        expected.fill(Qt::white);
        QPainter(&expected).drawImage(0, 0, page);
        const QImage flat = flattenOnWhite(page);
        QCOMPARE(flat.format(), QImage::Format_RGB32);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) {
                const QRgb a = flat.pixel(x, y), b = expected.pixel(x, y);
                QVERIFY2(qAbs(qRed(a) - qRed(b)) <= 1 && qAbs(qGreen(a) - qGreen(b)) <= 1 && qAbs(qBlue(a) - qBlue(b)) <= 1,
                         qPrintable(QString("%1,%2: %3 %4").arg(x).arg(y).arg(a, 0, 16).arg(b, 0, 16)));
            }
    }

    void idlePdfReleasesPages()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("doc.pdf");
        {
            QPdfWriter pdf(path);
            QPainter p(&pdf);
            for (int i = 0; i < 12; ++i) {
                if (i)
                    pdf.newPage();
                p.drawText(500, 900, QString("Pagina %1").arg(i));
            }
        }
        PdfView view;
        view.resize(700, 600);
        view.show();
        view.showRevision(path, 1, 0);
        QTRY_VERIFY(view.hasDocument() && view.visiblePagesReady());
        auto *bar = view.verticalScrollBar();
        for (int i = 0; i <= 12; ++i) {
            bar->setValue(bar->maximum() * i / 12);
            QTRY_VERIFY(view.visiblePagesReady());
        }
        bar->setValue(bar->maximum() / 2);
        QTRY_VERIFY(view.visiblePagesReady());
        QTest::qWait(100); // pagine vicine
        const qint64 scrolled = view.cachedImageBytes();
        view.trimIdleImages();
        QVERIFY(view.visiblePagesReady());
        QVERIFY2(view.cachedImageBytes() < scrolled / 2,
                 qPrintable(QString("%1 di %2").arg(view.cachedImageBytes()).arg(scrolled)));
        view.hide();
        view.trimIdleImages();
        QCOMPARE(view.cachedImageBytes(), 0);
        view.show();
        QTRY_VERIFY_WITH_TIMEOUT(view.visiblePagesReady(), 1000);
    }

    void strengthenTouchesOnlyTextEdges()
    {
        QImage img(20, 20, QImage::Format_RGB32);
        img.fill(Qt::white);
        for (int y = 5; y < 15; ++y)
            for (int x = 2; x < 8; ++x)
                img.setPixel(x, y, qRgb(128, 128, 128)); // "figura" grigia
        img.setPixel(12, 10, qRgb(200, 60, 60));         // colore
        img.setPixel(15, 10, qRgb(128, 128, 128));       // contorno di una lettera
        const QImage before = img;
        strengthenTextEdges(img);
        QVERIFY(qGray(img.pixel(15, 10)) < 90);
        QCOMPARE(img.pixel(12, 10), before.pixel(12, 10));
        QCOMPARE(img.pixel(4, 10), before.pixel(4, 10));
        QCOMPARE(img.pixel(0, 0), before.pixel(0, 0));
    }

    // Nitidezza: i pixel a schermo sono quelli disegnati dal motore PDF, senza ricampionamento.
    void pageIsPaintedPixelForPixel()
    {
        if (QStandardPaths::findExecutable("pdflatex").isEmpty())
            QSKIP("pdflatex non installato");
        QTemporaryDir dir;
        writeFile(dir.filePath("doc.tex"), sampleTex(40));
        QProcess tex;
        tex.setWorkingDirectory(dir.path());
        tex.start("pdflatex", {"-interaction=nonstopmode", "-no-shell-escape", "doc.tex"});
        QVERIFY(tex.waitForFinished(60000));
        QPdfDocument doc;
        QCOMPARE(doc.load(dir.filePath("doc.pdf")), QPdfDocument::Error::None);

        PdfView view;
        const qreal dpr = view.devicePixelRatioF();
        for (const int width : {641, 700, 873}) { // larghezze che danno posizioni frazionarie
            view.resize(width, 600);
            view.show();
            view.showRevision(dir.filePath("doc.pdf"), quint64(width), 0);
            QTRY_COMPARE(view.displayedRevision(), quint64(width));
            view.setZoomFactor(0.83);
            view.verticalScrollBar()->setValue(37);
            QTRY_VERIFY(view.visiblePagesReady());
            QTest::qWait(30);
            const QImage shown = view.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);

            const QSizeF pt = doc.pagePointSize(0) * (view.zoomFactor() * 96.0 / 72.0 * dpr);
            const QImage raw = doc.render(0, QSize(qRound(pt.width()), qRound(pt.height())));
            QImage page(raw.size(), QImage::Format_RGB32);
            page.fill(Qt::white);
            {
                QPainter p(&page);
                p.drawImage(0, 0, raw);
            }
            QElapsedTimer edges;
            edges.start();
            strengthenTextEdges(page);
            qInfo() << "contorni ms" << edges.nsecsElapsed() / 1e6 << "su" << page.size();
            const QString out = qEnvironmentVariable("LESTO_NITIDEZZA_DIR");
            if (!out.isEmpty()) {
                shown.save(out + QString("/schermo-%1.png").arg(width));
                page.save(out + QString("/motore-%1.png").arg(width));
            }
            // La posizione esatta può variare di un pixel: conta che una corrispondenza perfetta esista.
            // Una pagina più larga della vista resta centrata: si toglie lo scorrimento orizzontale.
            const int sx = view.horizontalScrollBar()->value();
            const QPoint guess(qRound(qMax(12 * dpr, (shown.width() - page.width()) / 2.0) - sx * dpr), qRound((12 - 37) * dpr));
            const QRect probe(QPoint(page.width() / 8, 60), QSize(page.width() / 2, 400));
            qint64 best = std::numeric_limits<qint64>::max();
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    qint64 diff = 0;
                    for (int y = probe.top(); y <= probe.bottom(); ++y)
                        for (int x = probe.left(); x <= probe.right(); ++x)
                            diff += qAbs(qGray(page.pixel(x, y)) - qGray(shown.pixel(QPoint(x + dx, y + dy) + guess)));
                    best = qMin(best, diff);
                }
            }
            QElapsedTimer t;
            t.start();
            for (int i = 0; i < 100; ++i)
                view.viewport()->repaint();
            qInfo() << "larghezza" << width << "dpr" << dpr << "differenza" << best << "ridisegno ms" << t.nsecsElapsed() / 1e8;
            QCOMPARE(best, 0);
        }
    }

    // Il punto sotto il puntatore resta fermo con rotella e pizzico; i pulsanti ingrandiscono attorno al centro.
    void pdfZoomKeepsThePointUnderThePointer()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("segno.pdf"));
        {
            QPdfWriter out(path);
            out.setPageSize(QPageSize(QPageSize::A4));
            out.setResolution(72);
            QPainter p(&out);
            p.fillRect(300, 300, 40, 40, Qt::black);
        }
        PdfView v;
        v.resize(700, 700);
        v.show();
        v.showRevision(path, 1, 0);
        QTRY_VERIFY(v.hasDocument() && v.visiblePagesReady());
        auto mark = [&]() -> QRect { // riquadro nero nella vista
            QTest::qWait(30);
            const QImage img = v.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
            QRect r;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x)
                    if (img.pixel(x, y) == qRgb(0, 0, 0))
                        r |= QRect(x, y, 1, 1);
            return r;
        };
        QTRY_VERIFY(!mark().isEmpty());
        const QPoint at = mark().center();
        const double z0 = v.zoomFactor();
        QSignalSpy zoomed(&v, &PdfView::zoomChanged);
        for (int i = 0; i < 4; ++i) {
            QWheelEvent w(at, v.viewport()->mapToGlobal(at), {}, {0, 120}, Qt::NoButton, Qt::ControlModifier,
                          Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(v.viewport(), &w);
        }
        QCOMPARE(zoomed.count(), 4);
        QVERIFY(v.zoomFactor() > z0 * 1.4);
        QTRY_VERIFY(v.visiblePagesReady());
        QVERIFY2((mark().center() - at).manhattanLength() <= 6,
                 qPrintable(QStringLiteral("%1,%2").arg(mark().center().x() - at.x()).arg(mark().center().y() - at.y())));

        const double z1 = v.zoomFactor();
        QNativeGestureEvent pinch(Qt::ZoomNativeGesture, QPointingDevice::primaryPointingDevice(), 2, at, at,
                                  v.viewport()->mapToGlobal(at), 0.25, {});
        QCoreApplication::sendEvent(v.viewport(), &pinch);
        QVERIFY(qAbs(v.zoomFactor() - z1 * 1.25) < 0.01);
        QTRY_VERIFY(v.visiblePagesReady());
        QVERIFY((mark().center() - at).manhattanLength() <= 8);

        v.zoomStep(0);
        QVERIFY(v.fitWidth());
        QVERIFY(qAbs(v.zoomFactor() - z0) < 0.01);
        // Più largo del pannello: il centro della pagina resta al centro.
        v.setZoomFactor(z0 * 2);
        const QScrollBar *h = v.horizontalScrollBar();
        QVERIFY(h->maximum() > 0 && qAbs(h->value() - h->maximum() / 2) <= 2);
    }

    // Ogni formula della libreria deve compilare davvero, senza errori, nel testo.
    void everyFormulaCompiles()
    {
        const auto &all = FormulaLibrary::instance().all();
        QVERIFY2(all.size() > 180, qPrintable(QString::number(all.size())));
        if (QStandardPaths::findExecutable("pdflatex").isEmpty())
            QSKIP("pdflatex non installato");
        QString tex = "\\documentclass{article}\n\\usepackage[utf8]{inputenc}\n\\usepackage{amsmath,amssymb}\n"
                      "\\usepackage[landscape,margin=1cm]{geometry}\n\\begin{document}\n";
        QString section;
        for (const CompletionEntry &e : all) {
            if (e.section != section) {
                section = e.section;
                tex += "\\section*{" + section + "}\n";
            }
            tex += "\\noindent\\texttt{" + e.trigger.mid(1) + "}:\\quad\n" + expandSnippet(wrapInMath(e, false), "").text +
                   "\n\n";
        }
        tex += "\\end{document}\n";
        const QString out = qEnvironmentVariable("LESTO_FORMULE_DIR");
        QTemporaryDir tmp;
        const QString dir = out.isEmpty() ? tmp.path() : out;
        writeFile(dir + "/formule.tex", tex.toUtf8());
        QProcess p;
        p.setWorkingDirectory(dir);
        p.start("pdflatex", {"-interaction=nonstopmode", "-file-line-error", "-no-shell-escape", "formule.tex"});
        QVERIFY(p.waitForFinished(60000));
        const QString log = QString::fromUtf8(p.readAll());
        for (const QString &l : log.split('\n'))
            if (l.startsWith("./formule.tex:") || l.startsWith("! "))
                qWarning().noquote() << l;
        QCOMPARE(p.exitCode(), 0);
    }
};

int main(int argc, char **argv)
{
    static QTemporaryDir home;
    qputenv("XDG_CACHE_HOME", (home.path() + "/cache").toUtf8());
    qputenv("XDG_CONFIG_HOME", (home.path() + "/config").toUtf8());
    qputenv("XDG_DATA_HOME", (home.path() + "/data").toUtf8());
    qputenv("XDG_STATE_HOME", (home.path() + "/state").toUtf8());
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QApplication::setOrganizationName("LestoLatexWritingTest");
    QApplication::setApplicationName("LestoLatexWritingTest");
    LatexWritingTests t;
    return QTest::qExec(&t, argc, argv);
}

#include "latex_writing_tests.moc"
