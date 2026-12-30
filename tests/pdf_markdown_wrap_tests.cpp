#include "DocumentController.h"
#include "ImageDocumentTab.h"
#include "LatexEditor.h"
#include "MainWindow.h"
#include "MarkdownPreviewPane.h"
#include "PdfDocumentTab.h"
#include "PdfView.h"
#include "SessionManager.h"
#include "ThemeManager.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QUrl>
#include <QtTest/QtTest>

#include <functional>

namespace {

bool spinUntil(const std::function<bool()> &pred, int timeoutMs = 10000)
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

bool generateMultiPagePdf(const QString &path, int numPages, const QString &tag = QStringLiteral("PAGINA"))
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    QPainter p(&writer);
    if (!p.isActive())
        return false;
    QFont f(QStringLiteral("Sans"), 14);
    p.setFont(f);
    for (int i = 1; i <= numPages; ++i) {
        if (i > 1)
            writer.newPage();
        p.drawText(60, 100, QStringLiteral("Documento Lesto %1_%2").arg(tag).arg(i));
        p.drawText(60, 140, QStringLiteral("Testo selezionabile e cercabile della pagina %1.").arg(i));
        if (i == 180)
            p.drawText(60, 200, QStringLiteral("MARCATORE_UNICO_PAGINA_180"));
    }
    p.end();
    return QFileInfo::exists(path) && QFileInfo(path).size() > 1000;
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

QAction *findActionByText(QMenu *menu, const QString &text)
{
    if (!menu)
        return nullptr;
    for (QAction *a : menu->actions()) {
        if (!a->isSeparator() && a->text() == text)
            return a;
    }
    return nullptr;
}

} // namespace

class PdfMarkdownWrapTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("LestoTestIncaricoD"));
        QCoreApplication::setApplicationName(QStringLiteral("LestoTestIncaricoD"));
        QSettings().clear();
        ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
    }

    // 1. Visualizzatore PDF (220 pagine, magic %PDF-, ricerca Ctrl+F, selezione/copia, zoom/adatta/inverti,
    //    password, corrotto, ricarica su disco, sessione, isolamento) + file binari con "Apri comunque come testo"
    void pdfViewer220PagesMagicSearchPasswordCorruptSessionAndBinary()
    {
        QTemporaryDir proj;
        const QString bigPdf = proj.path() + "/manuale_220p.pdf";
        QVERIFY(generateMultiPagePdf(bigPdf, 220));

        // Copia senza estensione .pdf per verificare il riconoscimento dal contenuto (%PDF-)
        const QString magicPdf = proj.path() + "/documento_senza_ext.dat";
        QVERIFY(QFile::copy(bigPdf, magicPdf));

        // PDF corrotto
        const QString corruptPdf = proj.path() + "/corrotto.pdf";
        writeFile(corruptPdf, "QUESTO NON E UN FILE PDF VALIDO!!!");

        // File binario non-PDF
        const QString binFile = proj.path() + "/archivio.bin";
        QByteArray binData;
        binData.append("BINHEADER");
        binData.append('\0');
        binData.append(QByteArrayLiteral("\x01\x02\x03\x04\x00\x7f\x05TESTO_LEGGIBILE_FINALE"));
        writeFile(binFile, binData);

        // PDF protetto da password tramite Ghostscript (se presente)
        const QString smallPdf = proj.path() + "/base_pwd.pdf";
        const QString lockedPdf = proj.path() + "/protetto.pdf";
        QVERIFY(generateMultiPagePdf(smallPdf, 2, QStringLiteral("SEGRETO")));
        bool hasEncryptedPdf = false;
        if (!QStandardPaths::findExecutable(QStringLiteral("gs")).isEmpty()) {
            QProcess gs;
            gs.start(QStringLiteral("gs"),
                     {QStringLiteral("-q"), QStringLiteral("-dNOPAUSE"), QStringLiteral("-dBATCH"),
                      QStringLiteral("-sDEVICE=pdfwrite"), QStringLiteral("-sOwnerPassword=lesto123"),
                      QStringLiteral("-sUserPassword=lesto123"),
                      QStringLiteral("-sOutputFile=") + lockedPdf, smallPdf});
            if (gs.waitForFinished(10000) && gs.exitCode() == 0 && QFileInfo(lockedPdf).size() > 500)
                hasEncryptedPdf = true;
        }

        // Verifica classificazione statica dal contenuto
        QCOMPARE(DocumentController::detectFileKind(bigPdf), DocumentKind::Pdf);
        QCOMPARE(DocumentController::detectFileKind(magicPdf), DocumentKind::Pdf);
        QCOMPARE(DocumentController::detectFileKind(corruptPdf), DocumentKind::Pdf);
        QCOMPARE(DocumentController::detectFileKind(binFile), DocumentKind::Binary);

        {
            MainWindow win;
            win.resize(1280, 820);
            showAndActivate(win);
            win.openFolder(proj.path(), true);

            // 1a) Apre PDF da 220 pagine: deve aprirsi in PdfDocumentTab e renderizzare la prima pagina
            win.openFile(bigPdf, true, false);
            PdfDocumentTab *pdfTab = win.activePdfTab();
            QVERIFY2(pdfTab != nullptr, "Un file PDF deve aprirsi in una scheda PdfDocumentTab!");
            QVERIFY(win.editor() == nullptr);
            QVERIFY(spinUntil([&] { return pdfTab->pdfView()->hasDocument() && pdfTab->pageCount() == 220; }, 8000));
            QVERIFY(pdfTab->pdfView()->visiblePagesReady());

            // Isolamento: mai salvabile come testo, nessuna bozza
            QVERIFY(!win.saveTab(win.activeTabIndex(), false));
            QVERIFY(!win.activeTab()->editor);
            QCOMPARE(win.activeTab()->kind, DocumentKind::Pdf);

            // Zoom, adatta pagina, adatta larghezza, inverti pagina
            pdfTab->pdfView()->setZoomFactor(1.4);
            QVERIFY(qAbs(pdfTab->zoomFactor() - 1.4) < 0.05);
            pdfTab->pdfView()->setFitPage();
            QVERIFY(pdfTab->pdfView()->fitPage());
            pdfTab->pdfView()->setFitWidth();
            QVERIFY(pdfTab->fitWidth());
            pdfTab->setInvertPages(true);
            QVERIFY(pdfTab->pdfView()->invertPages());
            pdfTab->setInvertPages(false);

            // Ricerca asincrona con Ctrl+F su PDF 220 pagine -> salta esattamente a pagina 180!
            QTest::keyClick(pdfTab->pdfView(), Qt::Key_F, Qt::ControlModifier);
            QCoreApplication::processEvents();
            QVERIFY(pdfTab->searchBarWidget()->isVisible());
            pdfTab->searchInput()->setText(QStringLiteral("MARCATORE_UNICO_PAGINA_180"));
            QVERIFY(spinUntil([&] {
                return !pdfTab->pdfView()->isSearching() && pdfTab->pdfView()->searchMatchCount() == 1;
            }, 8000));
            QCOMPARE(pdfTab->currentPage(), 179); // 0-based -> pagina 180
            QCOMPARE(pdfTab->searchCountLabel()->text(), QStringLiteral("1 di 1"));
            pdfTab->closeSearchBar();
            QVERIFY(!pdfTab->searchBarWidget()->isVisible());

            // Selezione e copia testo (nei limiti Qt PDF 6.4): seleziona su pagina 1
            pdfTab->pdfView()->scrollToPage(0, 0.0);
            QVERIFY(spinUntil([&] { return pdfTab->pdfView()->visiblePagesReady(); }, 5000));
            const QRect vp = pdfTab->pdfView()->viewport()->rect();
            // Trascina su tutta la fascia di testo della pagina 1
            QPoint p1(vp.width() / 8, 40);
            QPoint p2(vp.width() * 7 / 8, qMin(vp.height() - 20, 420));
            QTest::mousePress(pdfTab->pdfView()->viewport(), Qt::LeftButton, Qt::NoModifier, p1);
            QTest::mouseMove(pdfTab->pdfView()->viewport(), p2);
            QTest::mouseRelease(pdfTab->pdfView()->viewport(), Qt::LeftButton, Qt::NoModifier, p2);
            QVERIFY(spinUntil([&] { return pdfTab->pdfView()->hasSelection(); }, 4000));
            QApplication::clipboard()->clear();
            pdfTab->pdfView()->copySelection();
            QVERIFY2(QApplication::clipboard()->text().contains(QStringLiteral("Lesto")),
                     qPrintable("Testo copiato dal PDF: " + QApplication::clipboard()->text()));

            // Salto a pagina 50 + zoom 1.35 + ricarica AUTOMATICA dal watcher (senza reloadFromDisk() diretto!)
            // verificando anche che la selezione precedente venga azzerata al cambio revisione!
            QVERIFY(pdfTab->pdfView()->hasSelection());
            pdfTab->pdfView()->setZoomFactor(1.35);
            pdfTab->pdfView()->scrollToPage(50, 0.0);
            QVERIFY(spinUntil([&] { return pdfTab->currentPage() == 50 && pdfTab->pdfView()->visiblePagesReady(); }, 5000));

            // Creare un file vicino nella stessa directory NON deve ricaricare il PDF!
            const quint64 revBeforeNeighbor = pdfTab->pdfView()->displayedRevision();
            writeFile(proj.path() + QStringLiteral("/vicino_estraneo.txt"), "non tocca il pdf\n");
            QTest::qWait(350);
            QCOMPARE(pdfTab->pdfView()->displayedRevision(), revBeforeNeighbor);

            // Sostituzione reale del PDF su disco -> il watcher deve rilevarla automaticamente!
            const quint64 revBefore = pdfTab->pdfView()->displayedRevision();
            const QString tmpNew = proj.path() + "/tmp_reload.pdf";
            QVERIFY(generateMultiPagePdf(tmpNew, 220, QStringLiteral("AGGIORNATO")));
            QFile::remove(bigPdf);
            QVERIFY(QFile::rename(tmpNew, bigPdf));
            QVERIFY2(spinUntil([&] { return pdfTab->pdfView()->displayedRevision() > revBefore; }, 8000),
                     "Il watcher di PdfDocumentTab non ha ricaricato automaticamente il PDF modificato su disco!");
            QCOMPARE(pdfTab->currentPage(), 50);
            QVERIFY(qAbs(pdfTab->zoomFactor() - 1.35) < 0.05);
            QVERIFY2(!pdfTab->pdfView()->hasSelection(),
                     "La selezione testo della vecchia revisione PDF è sopravvissuta allo swap!");

            // Reload fallito sopra una revisione valida -> banner errore visibile sopra la vecchia pagina!
            const QByteArray backupGoodPdf = [&] {
                QFile f(bigPdf);
                return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
            }();
            QSignalSpy failReloadSpy(pdfTab, &PdfDocumentTab::loadErrorOccurred);
            writeFile(bigPdf, "%PDF-1.7 troncato_corrotto");
            QVERIFY2(spinUntil([&] { return failReloadSpy.count() >= 1; }, 6000),
                     "Reload fallito su PDF troncato non ha emesso loadErrorOccurred!");
            QVERIFY2(pdfTab->errorBannerWidget() && pdfTab->errorBannerWidget()->isVisible(),
                     "Un reload PDF fallito deve mostrare un banner errore persistente sopra la vecchia pagina!");
            // Ripristina il PDF valido per il salvataggio sessione
            const quint64 revBeforeRestore = pdfTab->pdfView()->displayedRevision();
            writeFile(bigPdf, backupGoodPdf);
            QVERIFY(spinUntil([&] {
                return pdfTab->pdfView()->displayedRevision() > revBeforeRestore &&
                       !pdfTab->errorBannerWidget()->isVisible();
            }, 8000));

            // Salva sessione (pagina 50, zoom 1.35) prima di aprire altri file
            win.persistSession();

            // 1b) Riconoscimento dal contenuto (%PDF-) su file .dat
            win.openFile(magicPdf, true, false);
            QVERIFY2(win.activePdfTab() != nullptr, "File %PDF- con estensione .dat deve aprirsi come PDF!");
            QVERIFY(spinUntil([&] { return win.activePdfTab()->pageCount() == 220; }, 5000));

            // 1c) PDF corrotto: messaggio chiaro, mai testo binario nell'editor
            win.openFile(corruptPdf, true, false);
            PdfDocumentTab *corruptTab = win.activePdfTab();
            QVERIFY(corruptTab != nullptr);
            QVERIFY(spinUntil([&] { return !corruptTab->lastError().isEmpty(); }, 5000));
            QVERIFY2(corruptTab->lastError().contains(QStringLiteral("corrotto"), Qt::CaseInsensitive) ||
                         corruptTab->lastError().contains(QStringLiteral("valido"), Qt::CaseInsensitive),
                     qPrintable("Errore PDF corrotto: " + corruptTab->lastError()));

            // 1d) PDF con password: prima prompt password, password sbagliata segnala errore identificato, password giusta apre!
            if (hasEncryptedPdf) {
                win.openFile(lockedPdf, true, false);
                PdfDocumentTab *pwdTab = win.activePdfTab();
                QVERIFY(pwdTab != nullptr);
                QVERIFY(spinUntil([&] { return pwdTab->isPasswordPromptVisible(); }, 5000));
                QSignalSpy pwdErrSpy(pwdTab, &PdfDocumentTab::loadErrorOccurred);
                pwdTab->submitPassword(QStringLiteral("sbagliata"));
                QVERIFY2(spinUntil([&] { return pwdErrSpy.count() >= 1; }, 5000),
                         "Il tentativo con password errata non ha emesso loadErrorOccurred!");
                QVERIFY(pwdErrSpy.last().at(2).toBool()); // passwordRequired == true
                QVERIFY(!pwdTab->pdfView()->hasDocument());
                QVERIFY(pwdTab->isPasswordPromptVisible());
                pwdTab->submitPassword(QStringLiteral("lesto123"));
                QVERIFY(spinUntil([&] { return pwdTab->pdfView()->hasDocument() && pwdTab->pageCount() == 2; }, 5000));
                QVERIFY(!pwdTab->isPasswordPromptVisible());
            }

            // 1e) File binario non-PDF -> avviso con "Apri comunque come testo (sola lettura)"
            win.openFile(binFile, true, false);
            QVERIFY(win.editor() == nullptr);
            QVERIFY(win.activePdfTab() == nullptr);
            QCOMPARE(win.activeTab()->kind, DocumentKind::Binary);
            auto *binPlaceholder = qobject_cast<BinaryFilePlaceholder *>(win.activeTab()->customWidget.data());
            QVERIFY(binPlaceholder != nullptr);
            binPlaceholder->openAsTextButton()->click();
            QVERIFY(spinUntil([&] { return win.editor() != nullptr && win.fileLoaded(); }, 5000));
            QVERIFY(win.editor()->isReadOnly());
            QVERIFY(win.editor()->text().contains(QStringLiteral("TESTO_LEGGIBILE_FINALE")));
            QVERIFY(!win.saveTab(win.activeTabIndex(), false));
        }

        // 1f) Riapre la cartella in una nuova MainWindow: la sessione ripristina pagina e zoom del PDF!
        {
            // Salva prima una sessione pulita con solo bigPdf a pagina 50 e zoom 1.35
            MainWindow w1;
            w1.resize(1280, 820);
            showAndActivate(w1);
            w1.openFolder(proj.path(), true);
            const QString canonBigPdf = QFileInfo(bigPdf).canonicalFilePath();
            for (int guard = 0; guard < 16 && w1.tabCount() > 0 && w1.activeTab() &&
                                w1.activeTab()->filePath != canonBigPdf; ++guard) {
                if (w1.tabCount() == 1 && w1.activeTab()->filePath.isEmpty())
                    break;
                w1.closeTab(w1.activeTabIndex());
            }
            w1.openFile(bigPdf, true, false);
            PdfDocumentTab *pt1 = w1.activePdfTab();
            QVERIFY(pt1 != nullptr);
            QVERIFY(spinUntil([&] { return pt1->pageCount() == 220; }, 5000));
            pt1->pdfView()->setZoomFactor(1.45);
            pt1->pdfView()->scrollToPage(60, 0.0);
            QVERIFY(spinUntil([&] { return pt1->currentPage() == 60; }, 3000));
            w1.persistSession();

            MainWindow w2;
            w2.resize(1280, 820);
            showAndActivate(w2);
            w2.openFolder(proj.path(), true);
            PdfDocumentTab *pt2 = w2.activePdfTab();
            QVERIFY2(pt2 != nullptr, "La sessione non ha ripristinato la scheda PDF!");
            QVERIFY(spinUntil([&] { return pt2->pdfView()->hasDocument() && pt2->currentPage() == 60; }, 8000));
            QVERIFY(qAbs(pt2->zoomFactor() - 1.45) < 0.08);
        }
    }

    // 2. Anteprima Markdown in tempo reale (GFM completo, codice colorato coi lexer di Lesto,
    //    immagini locali, blocco immagini remote/script/schemi, link locali in Lesto, foglio senza nome,
    //    modi Diviso/Solo sorgente/Solo anteprima/F6, scorrimento sincronizzato, 5.000 righe)
    void markdownLivePreview5000LinesGfmSecurityAndModes()
    {
        QTemporaryDir proj;
        const QString mdFile = proj.path() + "/note.md";
        const QString otherFile = proj.path() + "/altro.txt";
        const QString imgFile = proj.path() + "/diagramma.png";
        writeFile(otherFile, "Contenuto aperto dal link locale Markdown\n");

        QImage png(120, 60, QImage::Format_ARGB32);
        png.fill(QColor("#2563eb"));
        QVERIFY(png.save(imgFile, "PNG"));

        const QByteArray gfm =
            "# Titolo Principale\n\n"
            "- voce uno\n"
            "  - sottovoce **grassetto** e *corsivo* e ~~barrato~~\n"
            "- [ ] attivita aperta\n"
            "- [x] attivita completata\n\n"
            "> Citazione di prova\n\n"
            "| Colonna A | Colonna B |\n"
            "|---|---:|\n"
            "| 10 | 20 |\n\n"
            "```python\n"
            "def saluta(x):\n"
            "    return \"ciao\" # commento\n"
            "```\n\n"
            "![Locale](diagramma.png)\n"
            "![Remota](https://example.invalid/remota.png)\n\n"
            "<script>alert('xss')</script>\n\n"
            "[Apri locale](altro.txt)\n"
            "[Sito](https://example.org/docs)\n"
            "[Malevolo](javascript:alert(1))\n"
            "[FileScheme](file:///etc/passwd)\n";
        writeFile(mdFile, gfm);

        MainWindow win;
        win.resize(1280, 800);
        showAndActivate(win);

        // Creazione lazy: finché non si apre Markdown, m_mdPane NON esiste!
        QVERIFY2(win.markdownPreview() == nullptr, "MarkdownPreviewPane deve essere creato in modo pigro!");

        // Foglio senza nome impostato su Markdown: si aggiorna in tempo reale senza salvare!
        win.setActiveTabLanguage(QStringLiteral("markdown"));
        QVERIFY(win.markdownPreview() != nullptr);
        QVERIFY(win.markdownPreview()->isVisible());
        win.editor()->setText(QStringLiteral("# Bozza senza nome\n\nTesto immediato."));
        QVERIFY(spinUntil([&] {
            return win.markdownPreview()->renderedHtml().contains(QStringLiteral("Bozza senza nome"));
        }, 3000));

        // Apre file Markdown completo GFM
        win.openFolder(proj.path(), true);
        win.openFile(mdFile, true, false);
        QVERIFY(spinUntil([&] {
            return win.fileLoaded() && win.markdownPreview() &&
                   win.markdownPreview()->renderedHtml().contains(QStringLiteral("Titolo Principale"));
        }, 5000));

        const QString html = win.markdownPreview()->renderedHtml();
        QVERIFY(html.contains(QStringLiteral("<h1>")));
        QVERIFY(html.contains(QStringLiteral("<strong>grassetto</strong>")));
        QVERIFY(html.contains(QStringLiteral("<em>corsivo</em>")));
        QVERIFY(html.contains(QStringLiteral("<s>barrato</s>")));
        QVERIFY(html.contains(QStringLiteral("☐")));
        QVERIFY(html.contains(QStringLiteral("☑")));
        QVERIFY(html.contains(QStringLiteral("<blockquote>")));
        QVERIFY(html.contains(QStringLiteral("<table>")));
        // Blocco Python colorato con i colori di Lesto (<span style="color:...">)
        QVERIFY(html.contains(QStringLiteral("<pre class=\"code\">")));
        QVERIFY(html.contains(QStringLiteral("<span style=\"color:")));
        // Immagine locale inclusa, remota bloccata come segnaposto e zero script!
        QVERIFY(html.contains(QStringLiteral("<img src=\"localimg:")));
        QCOMPARE(win.markdownPreview()->lastRemoteImagesBlocked(), 1);
        QVERIFY(html.contains(QStringLiteral("Immagine remota non caricata")));
        QVERIFY(!html.contains(QStringLiteral("<script>")));
        QVERIFY(html.contains(QStringLiteral("&lt;script&gt;")));
        QCOMPARE(win.markdownPreview()->browser()->blockedNetworkRequestsForTest(), 0);

        // Sicurezza link: http(s) apre solo al clic, javascript:/file: bloccati, link locale apre in Lesto!
        QUrl openedExternal;
        win.markdownPreview()->setExternalUrlHandlerForTest([&](const QUrl &u) { openedExternal = u; });
        QSignalSpy blockedSpy(win.markdownPreview(), &MarkdownPreviewPane::blockedLinkClicked);

        emit win.markdownPreview()->browser()->anchorClicked(QUrl(QStringLiteral("javascript:alert(1)")));
        emit win.markdownPreview()->browser()->anchorClicked(QUrl(QStringLiteral("file:///etc/passwd")));
        QVERIFY(openedExternal.isEmpty());
        QCOMPARE(blockedSpy.count(), 2);

        emit win.markdownPreview()->browser()->anchorClicked(QUrl(QStringLiteral("https://example.org/docs")));
        QCOMPARE(openedExternal, QUrl(QStringLiteral("https://example.org/docs")));

        emit win.markdownPreview()->browser()->anchorClicked(QUrl(QStringLiteral("altro.txt")));
        QVERIFY(spinUntil([&] { return win.activeTab() && win.activeTab()->filePath.endsWith(QStringLiteral("altro.txt")); }, 3000));

        // Torna a note.md e verifica modi vista (Diviso, Solo sorgente, Solo anteprima, F6)
        win.openFile(mdFile, true, false);
        QVERIFY(win.markdownPreview()->isVisible());
        win.setViewMode(MainWindow::ViewMode::SourceOnly);
        QVERIFY(!win.markdownPreview()->isVisible());
        win.setViewMode(MainWindow::ViewMode::PdfOnly);
        QVERIFY(win.markdownPreview()->isVisible());
        QTest::keyClick(&win, Qt::Key_F6);
        QCoreApplication::processEvents();
        QVERIFY(!win.markdownPreview()->isVisible());
        win.setViewMode(MainWindow::ViewMode::Split);
        QVERIFY(win.markdownPreview()->isVisible());

        // Markdown di 5.000 sezioni (10.000 righe) modificato in continuo: aggiornamento live in-place,
        // navigazione #slug, scorrimento fino in fondo, aggiunta in coda e cambio tema chiaro/scuro.
        QStringList bigMd;
        bigMd.reserve(5000);
        for (int i = 0; i < 5000; ++i)
            bigMd << QStringLiteral("## Sezione %1\nParagrafo con **testo** numero %1.").arg(i);
        QSignalSpy fullSpy(win.markdownPreview(), &MarkdownPreviewPane::previewUpdated);
        win.editor()->setText(bigMd.join('\n'));
        QVERIFY(spinUntil([&] {
            return fullSpy.count() >= 1 &&
                   win.markdownPreview()->renderedHtml().contains(QStringLiteral("Sezione 4999"));
        }, 8000));
        QTextDocument *liveDoc = win.markdownPreview()->browser()->document();
        QVERIFY(liveDoc != nullptr);
        QVERIFY(liveDoc->lastBlock().text().contains(QStringLiteral("4999")));

        // Scorrimento sincronizzato + navigazione interna #slug senza <a name>
        win.editor()->scrollToDocLine(2500);
        QCoreApplication::processEvents();
        const int sbAt2500 = win.markdownPreview()->browser()->verticalScrollBar()->value();
        QVERIFY(sbAt2500 > 0);
        emit win.markdownPreview()->browser()->anchorClicked(QUrl(QStringLiteral("#sezione-4000")));
        QCoreApplication::processEvents();
        QVERIFY2(win.markdownPreview()->browser()->verticalScrollBar()->value() > sbAt2500,
                 "Il clic su #sezione-4000 non ha fatto scorrere l'anteprima in avanti!");

        // Modifica live in testa: diff-patch in-place sullo stesso QTextDocument
        fullSpy.clear();
        win.editor()->setCursorPosition(0, 0);
        win.editor()->scrollToDocLine(0);
        win.editor()->setFocus();
        QTest::keyClicks(win.editor(), "MOD_LIVE_5000 ");
        QVERIFY(spinUntil([&] {
            return fullSpy.count() >= 1 &&
                   win.markdownPreview()->renderedHtml().contains(QStringLiteral("MOD_LIVE_5000"));
        }, 5000));
        QCOMPARE(win.markdownPreview()->browser()->document(), liveDoc);
        QVERIFY(liveDoc->firstBlock().text().contains(QStringLiteral("MOD_LIVE_5000")));

        // Scorrimento fino in fondo + aggiunta in coda (scenario m5.sh): resta in fondo in-place
        const int lastLine = qMax(0, win.editor()->lines() - 1);
        win.editor()->setCursorPosition(lastLine, win.editor()->text(lastLine).size());
        win.editor()->scrollToDocLine(lastLine);
        QCoreApplication::processEvents();
        QScrollBar *mdSb = win.markdownPreview()->browser()->verticalScrollBar();
        QVERIFY2(mdSb->maximum() > 0 && mdSb->value() >= mdSb->maximum() - 8,
                 "Lo scorrimento a fine documento non ha raggiunto il fondo dell'anteprima!");

        fullSpy.clear();
        QTest::keyClick(win.editor(), Qt::Key_Return);
        QTest::keyClicks(win.editor(), "## ULTIMA_SEZIONE_5000");
        QVERIFY(spinUntil([&] {
            return fullSpy.count() >= 1 &&
                   win.markdownPreview()->renderedHtml().contains(QStringLiteral("ULTIMA_SEZIONE_5000"));
        }, 5000));
        QCOMPARE(win.markdownPreview()->browser()->document(), liveDoc);
        QVERIFY(liveDoc->lastBlock().text().contains(QStringLiteral("ULTIMA_SEZIONE_5000")));
        QVERIFY2(mdSb->value() >= mdSb->maximum() - 8,
                 "Dopo l'aggiunta in coda l'anteprima ha perso la posizione a fine documento!");

        // Cambio tema chiaro/scuro: rebuild incrementale pulito con posizione di lettura preservata
        const ThemeManager::Mode origMode = ThemeManager::instance().mode();
        const ThemeManager::Mode otherMode =
            (origMode == ThemeManager::Mode::Light) ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light;
        fullSpy.clear();
        ThemeManager::instance().setMode(otherMode);
        QVERIFY(spinUntil([&] { return fullSpy.count() >= 1; }, 5000));
        QVERIFY(win.markdownPreview()->browser()->document()->lastBlock().text().contains(
            QStringLiteral("ULTIMA_SEZIONE_5000")));
        QVERIFY2(mdSb->maximum() > 0 && mdSb->value() >= mdSb->maximum() - 8,
                 qPrintable(QStringLiteral("Dopo cambio tema 1: val=%1 max=%2 edTop=%3 edLines=%4 edBottom=%5")
                                .arg(mdSb->value())
                                .arg(mdSb->maximum())
                                .arg(win.editor()->firstVisibleDocLine())
                                .arg(win.editor()->lines())
                                .arg(win.editor()->isScrolledToBottom())));

        fullSpy.clear();
        ThemeManager::instance().setMode(origMode);
        QVERIFY(spinUntil([&] { return fullSpy.count() >= 1; }, 5000));
        QVERIFY(win.markdownPreview()->browser()->document()->lastBlock().text().contains(
            QStringLiteral("ULTIMA_SEZIONE_5000")));
        QVERIFY2(mdSb->maximum() > 0 && mdSb->value() >= mdSb->maximum() - 8,
                 qPrintable(QStringLiteral("Dopo cambio tema 2: val=%1 max=%2 edTop=%3 edLines=%4 edBottom=%5")
                                .arg(mdSb->value())
                                .arg(mdSb->maximum())
                                .arg(win.editor()->firstVisibleDocLine())
                                .arg(win.editor()->lines())
                                .arg(win.editor()->isScrolledToBottom())));
    }

    // 3. A capo automatico (Alt+Z): voce in Visualizza, ricordato per linguaggio, non altera contenuto,
    //    preserva posizione e numeri di riga, fluido su 10.000 righe e righe da 100.000 caratteri!
    void wordWrapAltZPerLanguageAnd100kCharLines()
    {
        QSettings().remove(QStringLiteral("editor/wordWrap"));

        MainWindow win;
        win.resize(1100, 720);
        showAndActivate(win);

        QMenu *viewMenu = findMenuByTitle(win.menuBar(), QStringLiteral("Visualizza"));
        QVERIFY(viewMenu != nullptr);
        QAction *wrapAct = findActionByText(viewMenu, QStringLiteral("A capo automatico"));
        QVERIFY(wrapAct != nullptr);
        QCOMPARE(wrapAct->shortcut(), QKeySequence(Qt::ALT | Qt::Key_Z));
        QVERIFY(wrapAct->isCheckable());

        // Default di oggi: text/markdown/latex = true; cpp/python = false
        LatexEditor *ed = win.editor();
        QVERIFY(ed->wordWrapEnabled());
        QVERIFY(wrapAct->isChecked());

        win.setActiveTabLanguage(QStringLiteral("cpp"));
        QVERIFY(!ed->wordWrapEnabled());
        QVERIFY(!wrapAct->isChecked());

        // Genera 10.000 righe + una riga da 100.000 caratteri!
        QStringList lines;
        lines.reserve(10002);
        for (int i = 0; i < 10000; ++i)
            lines << QStringLiteral("int valore_%1 = %1 * 2; // commento di lunghezza moderata sulla riga %1").arg(i);
        lines << QString(100000, QLatin1Char('x'));
        const QString fullContent = lines.join('\n');
        ed->setText(fullContent);
        ed->setModified(false);
        ed->scrollToDocLine(3000);
        // Seleziona un intervallo multiriga (avanti) prima di Alt+Z (x2.sh)
        ed->setSelection(3000, 2, 3002, 8);
        ed->setFocus();
        QCoreApplication::processEvents();
        const int lineCountBefore = ed->lines();
        const int topBefore = ed->firstVisibleDocLine();
        const long anchorBefore = ed->SendScintilla(QsciScintillaBase::SCI_GETANCHOR);
        const long caretBefore = ed->SendScintilla(QsciScintillaBase::SCI_GETCURRENTPOS);
        const QString selTextBefore = ed->selectedText();
        QVERIFY(!selTextBefore.isEmpty());

        // Alt+Z attiva wrap su cpp: veloce (< 250 ms anche su 10.000 righe + 100k chars),
        // non cambia contenuto/modified, numeri di riga identici, posizione e selezione preservate!
        QElapsedTimer t;
        t.start();
        QTest::keyClick(ed, Qt::Key_Z, Qt::AltModifier);
        QCoreApplication::processEvents();
        const qint64 wrapOnMs = t.elapsed();
        QVERIFY2(ed->wordWrapEnabled(), "Alt+Z non ha attivato l'a capo automatico!");
        QVERIFY(wrapAct->isChecked());
        QVERIFY(!ed->isModified());
        QCOMPARE(ed->lines(), lineCountBefore);
        QCOMPARE(ed->text(), fullContent);
        QCOMPARE(ed->SendScintilla(QsciScintillaBase::SCI_GETANCHOR), anchorBefore);
        QCOMPARE(ed->SendScintilla(QsciScintillaBase::SCI_GETCURRENTPOS), caretBefore);
        QCOMPARE(ed->selectedText(), selTextBefore);
        QVERIFY2(qAbs(ed->firstVisibleDocLine() - topBefore) <= 2,
                 qPrintable(QStringLiteral("Posizione saltata dopo Alt+Z: prima=%1 dopo=%2")
                                .arg(topBefore)
                                .arg(ed->firstVisibleDocLine())));
        QVERIFY2(wrapOnMs < 250, qPrintable(QStringLiteral("Alt+Z troppo lento su 10k righe + 100k: %1 ms").arg(wrapOnMs)));

        // Anche una selezione all'indietro (anchor > caret) deve restare identica dopo Alt+Z OFF!
        ed->SendScintilla(QsciScintillaBase::SCI_SETSEL, caretBefore, anchorBefore);
        QCoreApplication::processEvents();
        QTest::keyClick(ed, Qt::Key_Z, Qt::AltModifier);
        QCoreApplication::processEvents();
        QVERIFY(!ed->wordWrapEnabled());
        QCOMPARE(ed->SendScintilla(QsciScintillaBase::SCI_GETANCHOR), caretBefore);
        QCOMPARE(ed->SendScintilla(QsciScintillaBase::SCI_GETCURRENTPOS), anchorBefore);
        QCOMPARE(ed->selectedText(), selTextBefore);
        QCOMPARE(ed->text(), fullContent);

        // Riattiva Alt+Z su cpp per verificare la persistenza per linguaggio
        QTest::keyClick(ed, Qt::Key_Z, Qt::AltModifier);
        QCoreApplication::processEvents();
        QVERIFY(ed->wordWrapEnabled());

        // Scelta ricordata per linguaggio (cpp = true, python resta false!)
        LatexEditor *py = win.newUntitledTab(QStringLiteral("python"));
        QVERIFY2(!py->wordWrapEnabled(), "La scelta per cpp non deve alterare il default di python!");
        LatexEditor *cpp2 = win.newUntitledTab(QStringLiteral("cpp"));
        QVERIFY2(cpp2->wordWrapEnabled(), "La scelta Alt+Z per cpp non è stata ricordata!");

        // Alt+Z spegne wrap su cpp2 (scheda attiva) -> ricordato come false
        cpp2->setFocus();
        QCoreApplication::processEvents();
        QTest::keyClick(cpp2, Qt::Key_Z, Qt::AltModifier);
        QCoreApplication::processEvents();
        QVERIFY(!cpp2->wordWrapEnabled());
        QVERIFY(!LatexEditor::savedWordWrapForLanguage(QStringLiteral("cpp")));
    }

    // 4. E1 (x3.sh + binario con NUL dopo 8 KB + reload su disco):
    //    - .md / .cpp che cita "%PDF-1.7" si apre come testo modificabile (non PDF corrotto!)
    //    - firma %PDF- vale solo a offset 0 e solo per file senza estensione testuale nota
    //    - file binario con NUL dopo 8 KB (e reload che trasforma testo in binario) non è mai testo salvabile
    void x3_markdownWithPdfSignatureAndBinaryNulAfter8KB()
    {
        QTemporaryDir proj;

        // 4a) x3.sh: Markdown che menziona "%PDF-1.7"
        const QString mdPath = proj.path() + QStringLiteral("/formati.md");
        writeFile(mdPath, "# Formati\n\nUn PDF inizia con la firma %PDF-1.7 nei primi byte.\n");

        const QString cppPath = proj.path() + QStringLiteral("/doc.cpp");
        writeFile(cppPath, "// Esempio firma %PDF-1.4\nint main() { return 0; }\n");

        // File senza estensione testuale nota con %PDF-1.7 NON a offset 0 -> resta testo!
        const QString datNotStart = proj.path() + QStringLiteral("/appunti.dat");
        writeFile(datNotStart, "Nota informativa: i file PDF usano %PDF-1.7 all'inizio.\n");

        // File senza estensione testuale nota che inizia a offset 0 con %PDF-1.7 ma corrotto -> PDF con ripiego testo
        const QString datFakePdf = proj.path() + QStringLiteral("/finto.dat");
        writeFile(datFakePdf, "%PDF-1.7 questo non è davvero un PDF valido\nseconda riga\n");

        // File con 12 KB ASCII + byte NUL dopo 8 KB -> deve diventare binario non salvabile!
        const QString lateNulPath = proj.path() + QStringLiteral("/late_nul.txt");
        QByteArray lateNul(12000, 'A');
        lateNul.append('\0');
        lateNul.append("PAYLOAD_DOPO_NUL_12KB");
        writeFile(lateNulPath, lateNul);

        // File inizialmente testo che diventa binario su disco dopo apertura
        const QString morphPath = proj.path() + QStringLiteral("/diventa_bin.txt");
        writeFile(morphPath, "ciao testo pulito\n");

        MainWindow win;
        win.resize(1280, 820);
        showAndActivate(win);
        win.openFolder(proj.path(), true);

        // x3.sh: formati.md deve aprirsi come Markdown modificabile, NON PDF!
        win.openFile(mdPath, true, false);
        QVERIFY2(spinUntil([&] {
            return win.activeTab() && win.activeTab()->kind == DocumentKind::Text && win.editor() != nullptr &&
                   win.fileLoaded();
        }, 4000),
                 "x3.sh: formati.md è stato classificato erroneamente come PDF invece di Markdown!");
        QCOMPARE(win.activeTab()->languageId, QStringLiteral("markdown"));
        QVERIFY(!win.editor()->isReadOnly());
        QVERIFY(win.editor()->text().contains(QStringLiteral("%PDF-1.7")));
        win.editor()->setFocus();
        QTest::keyClicks(win.editor(), QStringLiteral("OK "));
        QVERIFY(win.editor()->text().startsWith(QStringLiteral("OK ")));
        QVERIFY(win.saveTab(win.activeTabIndex(), false));

        // doc.cpp con %PDF-1.4 nei commenti -> C++ modificabile
        win.openFile(cppPath, true, false);
        QVERIFY(spinUntil([&] {
            return win.activeTab() && win.activeTab()->kind == DocumentKind::Text && win.editor() != nullptr &&
                   win.fileLoaded();
        }, 4000));
        QCOMPARE(win.activeTab()->languageId, QStringLiteral("cpp"));
        QVERIFY(!win.editor()->isReadOnly());

        // appunti.dat con %PDF-1.7 a metà riga (non offset 0) -> testo modificabile
        win.openFile(datNotStart, true, false);
        QVERIFY(spinUntil([&] {
            return win.activeTab() && win.activeTab()->kind == DocumentKind::Text && win.editor() != nullptr &&
                   win.fileLoaded();
        }, 4000));
        QVERIFY(!win.editor()->isReadOnly());

        // finto.dat inizia a offset 0 con %PDF-1.7 ma corrotto -> PDF con ripiego sicuro a testo sola lettura
        win.openFile(datFakePdf, true, false);
        QVERIFY(win.activeTab() && win.activeTab()->kind == DocumentKind::Pdf);
        PdfDocumentTab *fakePdfTab = win.activePdfTab();
        QVERIFY(fakePdfTab != nullptr);
        QVERIFY(spinUntil([&] { return !fakePdfTab->lastError().isEmpty(); }, 5000));
        QPushButton *fallbackBtn = fakePdfTab->openAsTextFallbackButton();
        QVERIFY2(fallbackBtn != nullptr && fallbackBtn->isVisible(),
                 "Un PDF rilevato per contenuto e non valido deve offrire il ripiego sicuro come testo!");
        fallbackBtn->click();
        QVERIFY(spinUntil([&] {
            return win.activeTab() && win.activeTab()->kind == DocumentKind::Text && win.editor() != nullptr &&
                   win.fileLoaded();
        }, 4000));
        QVERIFY(win.editor()->isReadOnly());
        QVERIFY(win.editor()->text().contains(QStringLiteral("seconda riga")));
        QVERIFY(!win.saveTab(win.activeTabIndex(), false));

        // Binario con NUL dopo 8 KB -> MAI aperto come testo modificabile/salvabile!
        win.openFile(lateNulPath, true, false);
        QVERIFY2(spinUntil([&] {
            return win.activeTab() && win.activeTab()->kind == DocumentKind::Binary && win.editor() == nullptr;
        }, 5000),
                 "Un file binario con NUL dopo 8 KB non deve aprirsi come testo salvabile!");
        QVERIFY(!win.saveTab(win.activeTabIndex(), false));
        auto *binPlaceholder = qobject_cast<BinaryFilePlaceholder *>(win.activeTab()->customWidget.data());
        QVERIFY(binPlaceholder != nullptr);
        binPlaceholder->openAsTextButton()->click();
        QVERIFY(spinUntil([&] { return win.editor() != nullptr && win.fileLoaded(); }, 5000));
        QVERIFY(win.editor()->isReadOnly());
        QVERIFY(win.editor()->text().contains(QChar(0x2400)));
        QVERIFY(win.editor()->text().contains(QStringLiteral("PAYLOAD_DOPO_NUL_12KB")));
        QVERIFY(!win.saveTab(win.activeTabIndex(), false));

        // File inizialmente testo che diventa binario su disco -> al reload diventa sola lettura e non salvabile!
        win.openFile(morphPath, true, false);
        QVERIFY(spinUntil([&] { return win.editor() != nullptr && win.fileLoaded(); }, 4000));
        QVERIFY(!win.editor()->isReadOnly());
        QByteArray binMorph(10000, 'B');
        binMorph.append('\0');
        binMorph.append("DIVENTATO_BINARIO");
        writeFile(morphPath, binMorph);
        QVERIFY(spinUntil([&] {
            return win.activeTab() &&
                   (win.activeTab()->kind == DocumentKind::Binary ||
                    (win.activeTab()->forceReadOnly && win.editor() && win.editor()->isReadOnly()));
        }, 5000));
        QVERIFY(!win.saveTab(win.activeTabIndex(), false));
    }

    // 5. E5: Sandbox immagini Markdown (blocca ../, percorsi assoluti e symlink esterni)
    //    e isolamento proprietario dei file esterni aperti da link Markdown (non inviati all'LSP del progetto!)
    void e5_markdownExternalLinkNoProjectLspAndImageSandbox()
    {
        QTemporaryDir outer;
        const QString projDir = outer.path() + QStringLiteral("/proj");
        const QString secretDir = outer.path() + QStringLiteral("/secret");
        QDir().mkpath(projDir);
        QDir().mkpath(secretDir);

        QImage insideImg(16, 16, QImage::Format_RGB32);
        insideImg.fill(Qt::green);
        QVERIFY(insideImg.save(projDir + QStringLiteral("/inside.png"), "PNG"));

        QImage secretImg(16, 16, QImage::Format_RGB32);
        secretImg.fill(Qt::red);
        const QString secretPng = secretDir + QStringLiteral("/secret.png");
        QVERIFY(secretImg.save(secretPng, "PNG"));

        // Symlink dentro projDir che punta fuori (a secret.png)
        const QString symlinkPng = projDir + QStringLiteral("/escape.png");
        QFile::link(secretPng, symlinkPng);

        const QString extPy = secretDir + QStringLiteral("/esterno.py");
        writeFile(extPy, "x = 42\n");
        const QString extTex = secretDir + QStringLiteral("/esterno.tex");
        writeFile(extTex, "\\documentclass{article}\n\\begin{document}\nEsterno\n\\end{document}\n");

        const QString mdPath = projDir + QStringLiteral("/readme.md");
        writeFile(mdPath, QStringLiteral("# Sandbox\n\n"
                                         "![ok](inside.png)\n\n"
                                         "![rel](../secret/secret.png)\n\n"
                                         "![abs](%1)\n\n"
                                         "![sym](escape.png)\n\n"
                                         "[apri esterno](../secret/esterno.py)\n\n"
                                         "[apri tex esterno](../secret/esterno.tex)\n")
                              .arg(secretPng)
                              .toUtf8());

        MainWindow win;
        win.resize(1200, 800);
        showAndActivate(win);
        win.openFolder(projDir, true);
        win.openFile(mdPath, true, false);
        QVERIFY(spinUntil([&] {
            return win.markdownPreview() && win.markdownPreview()->isVisible() &&
                   !win.markdownPreview()->renderedHtml().isEmpty();
        }, 5000));

        const QString html = win.markdownPreview()->renderedHtml();
        const QRegularExpressionMatch imgKey =
            QRegularExpression(QStringLiteral("<img src=\"(localimg:[0-9a-f]+)\"")).match(html);
        QVERIFY2(imgKey.hasMatch(),
                 "L'immagine interna al progetto deve essere renderizzata!");
        QVERIFY2(html.count(QStringLiteral("Immagine esterna non caricata")) == 3,
                 qPrintable("Tutte e 3 le immagini esterne (../, assoluta, symlink) devono essere bloccate! HTML:\n" + html));
        QVERIFY2(win.markdownPreview()->lastRemoteImagesBlocked() >= 3,
                 "Il contatore delle immagini esterne bloccate deve riflettere tutti e 3 i blocchi!");

        // Verifica caricamento effettivo della risorsa immagine nel browser (interna OK, esterna assente)
        const QVariant loadedInside =
            win.markdownPreview()->browser()->loadResource(QTextDocument::ImageResource, QUrl(imgKey.captured(1)));
        QVERIFY2(loadedInside.canConvert<QImage>() && !loadedInside.value<QImage>().isNull(),
                 "L'immagine locale consentita deve essere realmente caricata come QImage!");
        QCOMPARE(loadedInside.value<QImage>().pixelColor(0, 0), QColor(Qt::green));
        const QVariant loadedBlocked =
            win.markdownPreview()->browser()->loadResource(QTextDocument::ImageResource, QUrl(QStringLiteral("localimg:0000000000")));
        QVERIFY2(!loadedBlocked.isValid() || loadedBlocked.value<QImage>().isNull(),
                 "Nessuna immagine bloccata deve essere caricata!");

        // Clic sul link locale verso ../secret/esterno.py -> apre in Lesto MA con ownerProjectId == 0 (NON del progetto!)
        const ProjectId projId = win.activeTab()->ownerProjectId;
        QVERIFY(projId != 0);
        emit win.markdownPreview()->browser()->anchorClicked(QUrl(QStringLiteral("../secret/esterno.py")));
        QVERIFY(spinUntil([&] {
            return win.activeTab() && win.activeTab()->filePath.endsWith(QStringLiteral("esterno.py")) && win.fileLoaded();
        }, 4000));
        QVERIFY2(win.activeTab()->ownerProjectId == 0,
                 "Il file esterno aperto da link Markdown non deve ricevere l'ID del progetto attivo!");
        QVERIFY2(win.activeTab()->ownerProjectDir != QFileInfo(projDir).canonicalFilePath(),
                 "Il file esterno non deve avere la directory del progetto attivo come proprietario!");

        // G3 (ALTO): torna a readme.md e clicca sul link verso ../secret/esterno.tex (cartella MAI autorizzata!):
        // NON deve ereditare la fiducia del progetto né avviare compilazione LaTeX nella cartella esterna!
        win.openFile(mdPath, false, false);
        QVERIFY(spinUntil([&] {
            return win.activeTab() && win.activeTab()->filePath.endsWith(QStringLiteral("readme.md")) &&
                   win.markdownPreview() && win.markdownPreview()->isVisible();
        }, 4000));
        const int jobsBefore = win.preview()->startedJobs();
        int compileResults = 0;
        QObject::connect(win.preview(), &PreviewController::resultReady, &win, [&](const CompileResult &) {
            ++compileResults;
        });
        emit win.markdownPreview()->browser()->anchorClicked(QUrl(QStringLiteral("../secret/esterno.tex")));
        QVERIFY(spinUntil([&] {
            return win.activeTab() && win.activeTab()->filePath.endsWith(QStringLiteral("esterno.tex")) && win.fileLoaded();
        }, 4000));
        QTest::qWait(400);
        QVERIFY2(win.activeTab()->ownerProjectId == 0, "Il .tex esterno deve avere ownerProjectId == 0!");
        QVERIFY2(!win.activeTab()->explicitFileTrusted,
                 "ALTO: il .tex esterno aperto da link Markdown ha ereditato explicitFileTrusted dal progetto!");
        QVERIFY2(!win.preview()->isEnabled(),
                 "ALTO: l'anteprima/compilazione LaTeX è stata abilitata per un .tex in cartella mai autorizzata!");
        QVERIFY2(win.preview()->startedJobs() == jobsBefore && compileResults == 0,
                 "ALTO: una compilazione LaTeX è partita su un .tex esterno non autorizzato!");
    }

    void imageViewerTabPngSvgCorruptAndReload()
    {
        QTemporaryDir proj;
        const QString pngPath = proj.path() + QStringLiteral("/grafico.png");
        const QString svgPath = proj.path() + QStringLiteral("/schema.svg");
        const QString badPng = proj.path() + QStringLiteral("/corrotto.png");

        QImage img(320, 180, QImage::Format_ARGB32);
        img.fill(QColor(0x25, 0x63, 0xeb, 0xcc));
        QVERIFY(img.save(pngPath, "PNG"));
        writeFile(svgPath,
                  "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"120\" height=\"80\" viewBox=\"0 0 120 80\">"
                  "<rect width=\"120\" height=\"80\" fill=\"#2563eb\"/></svg>\n");
        writeFile(badPng, "not a valid png file");

        QCOMPARE(DocumentController::detectFileKind(pngPath), DocumentKind::Image);
        QCOMPARE(DocumentController::detectFileKind(svgPath), DocumentKind::Image);
        QCOMPARE(DocumentController::detectFileKind(badPng), DocumentKind::Image);

        MainWindow win;
        win.resize(1200, 800);
        showAndActivate(win);

        // 1) PNG valido: scheda ImageDocumentTab, dimensioni corrette, zoom e ricarica su modifica disco
        win.openFile(pngPath, true, false);
        QCOMPARE(win.activeTab()->kind, DocumentKind::Image);
        QVERIFY(win.editor() == nullptr);
        auto *imgTab = qobject_cast<ImageDocumentTab *>(win.activeTab()->customWidget.data());
        QVERIFY(imgTab != nullptr);
        QVERIFY(imgTab->hasImage());
        QCOMPARE(imgTab->imagePixelSize(), QSize(320, 180));
        imgTab->setActualSize();
        QVERIFY(qAbs(imgTab->zoomFactor() - 1.0) < 0.01);
        imgTab->zoomStep(1);
        QVERIFY(imgTab->zoomFactor() > 1.1);
        imgTab->setFitToWindow();
        QVERIFY(imgTab->fitToWindow());
        QVERIFY(!win.saveTab(win.activeTabIndex(), false));

        // Modifica su disco -> ricarica dimensioni aggiornate
        QImage img2(640, 240, QImage::Format_RGB32);
        img2.fill(Qt::green);
        QVERIFY(img2.save(pngPath, "PNG"));
        imgTab->reloadFromDisk();
        QCOMPARE(imgTab->imagePixelSize(), QSize(640, 240));

        // 2) SVG valido
        win.openFile(svgPath, true, false);
        QCOMPARE(win.activeTab()->kind, DocumentKind::Image);
        auto *svgTab = qobject_cast<ImageDocumentTab *>(win.activeTab()->customWidget.data());
        QVERIFY(svgTab != nullptr);
        QVERIFY(svgTab->hasImage());
        QCOMPARE(svgTab->imagePixelSize(), QSize(120, 80));

        // 3) PNG corrotto -> nessun crash, errore chiaro
        win.openFile(badPng, true, false);
        QCOMPARE(win.activeTab()->kind, DocumentKind::Image);
        auto *badTab = qobject_cast<ImageDocumentTab *>(win.activeTab()->customWidget.data());
        QVERIFY(badTab != nullptr);
        QVERIFY(!badTab->hasImage());
        QVERIFY(!badTab->lastError().isEmpty());

        // 4) Il PNG corrotto si apre davvero come testo, in sola lettura
        emit badTab->openAsReadOnlyTextRequested();
        QTRY_VERIFY(win.editor() && win.activeTab()->loadState == LoadState::Ready);
        QCOMPARE(win.activeTab()->kind, DocumentKind::Text);
        QVERIFY(win.activeTab()->forceReadOnly && win.editor()->isReadOnly());

        // 5) Il sorgente SVG si modifica e si salva
        win.openFile(svgPath, true, false);
        svgTab = qobject_cast<ImageDocumentTab *>(win.activeTab()->customWidget.data());
        QVERIFY(svgTab != nullptr);
        emit svgTab->openAsReadOnlyTextRequested();
        QTRY_VERIFY(win.editor() && win.activeTab()->loadState == LoadState::Ready);
        QCOMPARE(win.activeTab()->languageId, QStringLiteral("xml"));
        QVERIFY(!win.editor()->isReadOnly());
        QVERIFY(!win.activeTab()->draftId.isEmpty());
        win.editor()->append(QStringLiteral("<!-- modificato -->\n"));
        QVERIFY(win.saveTab(win.activeTabIndex(), false));
        QFile saved(svgPath);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(saved.readAll().endsWith("<!-- modificato -->\n"));
    }
};

QTEST_MAIN(PdfMarkdownWrapTests)
#include "pdf_markdown_wrap_tests.moc"
