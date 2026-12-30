#include <unistd.h>
// Suite di regressione per i 25 problemi di revisione-codex.md e il piano docs/ARCHITETTURA.md.
// Ogni passo aggiunge prima test che falliscono, poi la correzione architetturale.

#include "BottomPanel.h"
#include "DiffView.h"
#include "FileExplorer.h"
#include "GitClient.h"
#include "GitPanel.h"
#include "LanguageSelector.h"
#include "LatexEditor.h"
#include "LspClient.h"
#include "MainWindow.h"
#include "PdfView.h"
#include "PreviewController.h"
#include "PtyProcess.h"
#include "QuickOpenDialog.h"
#include "RunController.h"
#include "SearchPanel.h"
#include "SessionManager.h"
#include "TerminalWidget.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPdfDocument>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <functional>
#include <sys/stat.h>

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

void writeBytes(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
    QCOMPARE(f.write(data), qint64(data.size()));
    f.close();
}

QByteArray readBytes(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

} // namespace

class ArchMigrationTests : public QObject {
    Q_OBJECT

private slots:
    // #1: Apertura file con nome + recupero bozza: il caricamento asincrono dal disco NON deve cancellare la bozza!
    void doc1_namedFileRecoverySurvivesAsyncLoad()
    {
        QTemporaryDir proj;
        const QString file = proj.path() + "/prova.py";
        writeBytes(file, "x = 1\n");

        // Simula una bozza persistita da una precedente istanza terminata bruscamente
        const QString deadInst = QStringLiteral("inst-99999991-dead1");
        RecoveredDraft d;
        d.draftId = QStringLiteral("draft-doc1-test");
        d.filePath = QFileInfo(file).canonicalFilePath();
        d.projectDir = QFileInfo(proj.path()).canonicalFilePath();
        d.languageId = QStringLiteral("python");
        d.content = "x = 1\n# BOZZA_RECUPERATA_DOC1\n";
        d.cursorLine = 1;
        d.cursorCol = 5;
        d.instanceId = deadInst;
        SessionManager::saveDraft(d);

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        DocumentId expectedId = 0;
        bool loadCompleted = false;
        QObject::connect(win.documentController(), &DocumentController::documentLoadCompleted, &win,
                         [&](DocumentId doneId) {
                             if (expectedId != 0 && doneId == expectedId)
                                 loadCompleted = true;
                         });
        // Simula main.cpp: apre il file da riga di comando e recupera bozze
        win.openFile(file, true, false);
        expectedId = win.activeTab() ? win.activeTab()->id : 0;
        QVERIFY(expectedId != 0);
        win.recoverDraftsIfAny();
        // Attende esplicitamente il completamento reale del caricamento asincrono dal disco per quell'ID!
        QVERIFY2(spinUntil([&] { return loadCompleted; }, 5000),
                 "Il caricamento asincrono dal disco non ha emesso documentLoadCompleted per il documento atteso!");

        QVERIFY(win.editor() != nullptr);
        QVERIFY2(win.editor()->text().contains("BOZZA_RECUPERATA_DOC1"),
                 qPrintable("La bozza è stata sovrascritta dal caricamento asincrono: " + win.editor()->text()));
        QVERIFY2(win.editor()->isModified(), "La scheda con bozza recuperata deve restare modificata");
    }

    // #3: File illeggibile (chmod 200) resta LoadFailed + readOnly e NON può essere sovrascritto con 0 byte!
    void doc3_unreadableFileStaysReadOnlyUnsavable()
    {
        if (::geteuid() == 0)
            QSKIP("Richiede permessi di file reali: l'amministratore legge e scrive anche i file protetti.");
        QTemporaryDir proj;
        const QString file = proj.path() + "/segreto.py";
        writeBytes(file, "contenuto importante\n");
        QCOMPARE(::chmod(file.toLocal8Bit().constData(), 0200), 0);

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        bool loadFailed = false;
        QObject::connect(win.documentController(), &DocumentController::documentLoadFailed, &win,
                         [&](DocumentId, const QString &) { loadFailed = true; });
        win.openFile(file, true, false);
        QVERIFY2(spinUntil([&] { return loadFailed && win.activeTab() && win.activeTab()->loadState == LoadState::LoadFailed; }, 5000),
                 "La lettura del file illeggibile non ha raggiunto lo stato LoadFailed!");

        QVERIFY2(win.editor()->isReadOnly(), "Un file illeggibile deve restare in sola lettura!");
        QVERIFY2(!win.saveTab(win.activeTabIndex(), false), "saveTab su file illeggibile deve essere rifiutato!");

        ::chmod(file.toLocal8Bit().constData(), 0600);
        QCOMPARE(readBytes(file), QByteArray("contenuto importante\n"));
    }

    // #7: Dopo trascinamento (riordino) delle schede, Salva E Chiudi agiscono sulla scheda visibile!
    void doc7_dragReorderTabsSavesAndClosesDisplayedDoc()
    {
        QTemporaryDir proj;
        const QString fA = proj.path() + "/a.c";
        const QString fB = proj.path() + "/b.c";
        writeBytes(fA, "int a = 1;\n");
        writeBytes(fB, "int b = 2;\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFile(fA, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded() && win.editor()->text().contains("int a = 1;"); }, 3000));
        win.openFile(fB, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded() && win.editor()->text().contains("int b = 2;"); }, 3000));

        // Scambia le schede trascinando tab 0 -> 1 (come fa Qt su tabsMovable!)
        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        tabs->tabBar()->moveTab(0, 1);
        QCoreApplication::processEvents();

        // Attiva scheda visiva 0 (ora è b.c!), modifica e salva
        tabs->setCurrentIndex(0);
        QCoreApplication::processEvents();
        QVERIFY2(win.editor()->text().contains("int b = 2;"), qPrintable(win.editor()->text()));
        win.editor()->setText("int b = 999;\n");
        QVERIFY(win.saveTab(0, false));

        QCOMPARE(readBytes(fB), QByteArray("int b = 999;\n"));
        QCOMPARE(readBytes(fA), QByteArray("int a = 1;\n"));

        // Chiude la scheda visiva 0 (b.c): deve sopravvivere esattamente a.c, modificabile e salvabile!
        win.closeTab(0);
        QCOMPARE(win.tabCount(), 1);
        QCOMPARE(win.activeTab()->filePath, QFileInfo(fA).canonicalFilePath());
        QVERIFY(win.editor()->text().contains("int a = 1;"));
        win.editor()->setText("int a = 777;\n");
        QVERIFY(win.saveTab(0, false));
        QCOMPARE(readBytes(fA), QByteArray("int a = 777;\n"));
        QCOMPARE(readBytes(fB), QByteArray("int b = 999;\n"));
    }

    // #8: File Windows-1252 (0xe8) non viene corrotto a U+FFFD, e file CRLF conserva \r\n anche dopo Invio!
    void doc8_preservesEncodingBomAndCrlf()
    {
        QTemporaryDir proj;
        // 1) File Windows-1252 con 'è' (0xe8): byte non UTF-8
        const QString fLatin = proj.path() + "/latin.py";
        const QByteArray latinOrig = QByteArray("nome = \"caff\xe8\"\nx = 1\n");
        writeBytes(fLatin, latinOrig);

        // 2) File CRLF
        const QString fCrlf = proj.path() + "/crlf.py";
        writeBytes(fCrlf, "a = 1\r\nb = 2\r\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        // Apre latin.py: non essendo UTF-8 valido, DEVE restare protetto in sola lettura (non salvare U+FFFD!)
        win.openFile(fLatin, true, false);
        QTest::qWait(350);
        QVERIFY2(win.editor()->isReadOnly(), "Un file con byte non UTF-8 deve restare in sola lettura finché non si sceglie codifica!");
        QVERIFY(!win.saveTab(win.activeTabIndex(), false));
        QCOMPARE(readBytes(fLatin), latinOrig);

        // Riapre esplicitamente in Windows-1252, modifica una riga e salva: 'è' deve restare 0xe8 (non UTF-8 0xc3 0xa8)!
        QVERIFY(win.reopenTabWithEncoding(win.activeTabIndex(), TextEncoding::Windows1252));
        QVERIFY(!win.editor()->isReadOnly());
        QVERIFY(win.editor()->text().contains(QString::fromUtf8("caffè")));
        win.editor()->setText(QString::fromUtf8("nome = \"caffè\"\nx = 2\n"));
        QVERIFY(win.saveTab(win.activeTabIndex(), false));
        QCOMPARE(readBytes(fLatin), QByteArray("nome = \"caff\xe8\"\nx = 2\n"));

        // File UTF-8 con BOM: il BOM deve essere preservato al salvataggio!
        const QString fBom = proj.path() + "/bom.py";
        writeBytes(fBom, QByteArray("\xef\xbb\xbfx = 1\n"));
        win.openFile(fBom, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("x = 1"); }, 3000));
        win.editor()->setText("x = 42\n");
        QVERIFY(win.saveTab(win.activeTabIndex(), false));
        QCOMPARE(readBytes(fBom), QByteArray("\xef\xbb\xbfx = 42\n"));

        // Apre crlf.py, preme Invio sulla riga 0, digita "c = 3" e salva: tutte le righe devono restare CRLF!
        win.openFile(fCrlf, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("a = 1"); }, 3000));
        win.editor()->setCursorPosition(0, 5);
        QTest::keyClick(win.editor(), Qt::Key_Return);
        QTest::keyClicks(win.editor(), "c = 3");
        QVERIFY(win.saveTab(win.activeTabIndex(), false));
        const QByteArray savedCrlf = readBytes(fCrlf);
        QCOMPARE(savedCrlf, QByteArray("a = 1\r\nc = 3\r\nb = 2\r\n"));
    }

    // #2: Salva con nome GUI senza estensione -> aggiungendo .py coincide con un file esistente:
    // DEVE chiedere conferma sul percorso finale (pippo.py) e NON sovrascrivere se l'utente annulla!
    void doc2_saveAsAppendedExtensionConfirmsOverwrite()
    {
        QTemporaryDir proj;
        const QString existingPy = proj.path() + "/pippo.py";
        writeBytes(existingPy, "originale_prezioso = True\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.newUntitledTab(QStringLiteral("python"));
        win.editor()->setText("nuovo = 1\n");

        const QString withoutExt = proj.path() + "/pippo";
        bool overwriteAsked = false;
        QString confirmedPath;
        bool allowOverwrite = false;
        win.setSaveAsHooksForTest(
            [&](const QString &) { return withoutExt; },
            [&](const QString &finalPath) {
                overwriteAsked = true;
                confirmedPath = finalPath;
                return allowOverwrite;
            });

        // 1) Utente rifiuta sovrascrittura su pippo.py -> saveTab GUI deve restituire false e non toccare pippo.py!
        QVERIFY(!win.saveTab(win.activeTabIndex(), true));
        QVERIFY2(overwriteAsked, "Il flusso GUI Salva con nome non ha chiesto conferma sul percorso con estensione aggiunta!");
        QCOMPARE(confirmedPath, QFileInfo(existingPy).absoluteFilePath());
        QCOMPARE(readBytes(existingPy), QByteArray("originale_prezioso = True\n"));

        // 2) Utente conferma sovrascrittura -> saveTab GUI salva davvero su pippo.py
        overwriteAsked = false;
        allowOverwrite = true;
        QVERIFY(win.saveTab(win.activeTabIndex(), true));
        QVERIFY(overwriteAsked);
        QCOMPARE(readBytes(existingPy), QByteArray("nuovo = 1\n"));
    }

    // #11: Conflitto esterno A -> B -> C mentre il confronto mostra B:
    // confermare la sovrascrittura di B DEVE essere respinto se nel frattempo il disco è passato a C!
    void doc11_externalConflictRejectsStaleOverwrite()
    {
        QTemporaryDir proj;
        const QString file = proj.path() + "/conf.txt";
        writeBytes(file, "versione A\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFile(file, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("versione A"); }, 3000));

        // Modifica locale nell'editor
        win.editor()->setText("bozza locale\n");

        // Modifica esterna -> versione B (catturata dal dialogo di confronto)
        writeBytes(file, "versione B\n");
        DiskVersion diskB;
        QVERIFY(DiskVersion::readFromFile(file, diskB));

        // Prima che l'utente confermi, un altro processo scrive versione C!
        writeBytes(file, "versione C fondamentale\n");
        DiskVersion diskC;
        QVERIFY(DiskVersion::readFromFile(file, diskC));

        // Tentativo di sovrascrivere confermando diskB: DEVE fallire con needsConflictPrompt!
        const auto resStale = win.saveTabDirect(win.activeTabIndex(), {}, diskB, false);
        QVERIFY(!resStale.ok);
        QVERIFY2(resStale.needsConflictPrompt, "Sovrascrittura con DiskVersion B obsoleta deve essere respinta!");
        QCOMPARE(readBytes(file), QByteArray("versione C fondamentale\n"));

        // Confermando esattamente diskC invece la sovrascrittura riesce
        const auto resFresh = win.saveTabDirect(win.activeTabIndex(), {}, diskC, false);
        QVERIFY(resFresh.ok);
        QCOMPARE(readBytes(file), QByteArray("bozza locale\n"));
    }

    // #9: Se l'adozione della bozza fallisce (cartella destinazione non scrivibile),
    // la bozza originale NON deve mai essere eliminata!
    void draft9_failedAdoptionKeepsOriginal()
    {
        if (::geteuid() == 0)
            QSKIP("Richiede permessi di file reali: l'amministratore legge e scrive anche i file protetti.");
        SessionManager::clearAllDrafts();
        const QString deadInst = QStringLiteral("inst-99999992-dead9");
        const QString targetInst = QStringLiteral("inst-99999993-ro9");

        RecoveredDraft d;
        d.instanceId = deadInst;
        d.draftId = QStringLiteral("draft-keep-9");
        d.filePath = QStringLiteral("/tmp/fake9.py");
        d.languageId = QStringLiteral("python");
        d.content = "lavoro prezioso #9\n";
        SessionManager::saveDraft(d);

        // Rende la cartella destinazione sola lettura così saveDraft(adopted) fallisce
        const QString roDir = SessionManager::recoveryDir() + '/' + targetInst;
        QDir().mkpath(roDir);
        QCOMPARE(::chmod(roDir.toLocal8Bit().constData(), 0500), 0);

        SessionManager::adoptDraft(d, targetInst);

        ::chmod(roDir.toLocal8Bit().constData(), 0700);
        const auto rem = SessionManager::loadRecoverableDrafts(targetInst);
        bool foundOriginal = false;
        for (const auto &r : rem) {
            if (r.draftId == d.draftId && r.content == d.content)
                foundOriginal = true;
        }
        SessionManager::clearAllDrafts();
        QVERIFY2(foundOriginal, "La bozza originale è stata eliminata nonostante il fallimento dell'adozione!");
    }

    // #10: Due bozze diverse per lo stesso file (da due istanze morte) devono aprire
    // due schede distinte senza che la seconda sovrascriva la prima!
    void draft10_twoDraftsSameFileOpenDistinctTabs()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir proj;
        const QString file = proj.path() + "/condiviso.py";
        writeBytes(file, "base = 0\n");
        const QString canonFile = QFileInfo(file).canonicalFilePath();
        const QString canonProj = QFileInfo(proj.path()).canonicalFilePath();

        RecoveredDraft d1;
        d1.instanceId = QStringLiteral("inst-99999994-deadA");
        d1.draftId = QStringLiteral("draft-10-A");
        d1.projectDir = canonProj;
        d1.filePath = canonFile;
        d1.languageId = QStringLiteral("python");
        d1.content = "VERSIONE_BOZZA_A\n";
        SessionManager::saveDraft(d1);

        RecoveredDraft d2;
        d2.instanceId = QStringLiteral("inst-99999995-deadB");
        d2.draftId = QStringLiteral("draft-10-B");
        d2.projectDir = canonProj;
        d2.filePath = canonFile;
        d2.languageId = QStringLiteral("python");
        d2.content = "VERSIONE_BOZZA_B\n";
        SessionManager::saveDraft(d2);

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        QTest::qWait(300);

        bool sawA = false, sawB = false;
        for (int i = 0; i < win.tabCount(); ++i) {
            if (EditorTab *t = win.tabAt(i); t && t->editor) {
                if (t->editor->text().contains("VERSIONE_BOZZA_A"))
                    sawA = true;
                if (t->editor->text().contains("VERSIONE_BOZZA_B"))
                    sawB = true;
            }
        }
        SessionManager::clearAllDrafts();
        QVERIFY2(sawA && sawB, "Una delle due bozze dello stesso file è andata persa nel recupero!");
    }

    // Un SVG si apre come immagine: la bozza del suo sorgente deve tornare nella stessa scheda, legata al file.
    void draft10b_svgDraftReturnsToItsImageTab()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir proj;
        const QString file = proj.path() + "/schema.svg";
        writeBytes(file, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\"/>\n");
        const QString canonFile = QFileInfo(file).canonicalFilePath();

        RecoveredDraft d;
        d.instanceId = QStringLiteral("inst-99999996-deadS");
        d.draftId = QStringLiteral("draft-10-S");
        d.filePath = canonFile;
        d.languageId = QStringLiteral("xml");
        d.content = "<svg><!-- BOZZA_SVG --></svg>\n";
        SessionManager::saveDraft(d);

        DocumentController docs(QStringLiteral("inst-prova-svg"));
        const DocumentId id = docs.openFile(0, QString(), file, QString());
        QCOMPARE(docs.record(id)->kind, DocumentKind::Image);
        docs.recoverDrafts(QString(), canonFile, 0, QString());
        QTest::qWait(300); // la lettura asincrona dal disco non deve sovrascrivere la bozza

        const DocumentRecord *r = docs.record(id);
        const bool ok = r && r->kind == DocumentKind::Text && r->filePath == canonFile && r->hasRecoveredDraft &&
                        !r->forceReadOnly && r->editor && !r->editor->isReadOnly() &&
                        r->editor->text().contains(QStringLiteral("BOZZA_SVG"));
        const int count = docs.allDocumentIds().size();
        SessionManager::clearAllDrafts();
        QVERIFY2(ok, "La bozza del sorgente SVG non è tornata nella scheda del suo file!");
        QCOMPARE(count, 1);
    }

    // #12: Digitazione continua senza mai una pausa di 800 ms deve comunque persistere la bozza entro max-wait (5 s)!
    void draft12_continuousTypingPersistsWithinMaxWait()
    {
        SessionManager::clearAllDrafts();
        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.editor()->setFocus();

        // Digita un carattere ogni 250 ms (mai una pausa >= 800 ms) e misura QUANDO diventa leggibile
        // la prima generazione valida su disco (deve avvenire entro max-wait 5 s + tolleranza I/O!).
        writeBytes(SessionManager::instancesDir() + '/' + win.instanceId() + ".pid", "999998");
        QElapsedTimer elapsed;
        elapsed.start();
        qint64 firstSavedAtMs = -1;
        for (int i = 0; i < 23; ++i) {
            QTest::keyClick(win.editor(), Qt::Key_A);
            QTest::qWait(250);
            if (firstSavedAtMs < 0) {
                const auto drafts = SessionManager::loadRecoverableDrafts(QStringLiteral("other-verifier-inst"));
                for (const auto &d : drafts) {
                    if (d.instanceId == win.instanceId() && d.generation > 0 && !d.contentSha256.isEmpty() &&
                        d.content.contains("aaaaaaaaaa")) {
                        firstSavedAtMs = elapsed.elapsed();
                        break;
                    }
                }
            }
        }
        SessionManager::clearAllDrafts();
        QVERIFY2(firstSavedAtMs > 0 && firstSavedAtMs <= 5500,
                 qPrintable(QStringLiteral("Prima bozza valida salvata a %1 ms (atteso <= 5500 ms)!").arg(firstSavedAtMs)));
    }

    // #13: Rinominare un file con modifiche non salvate deve aggiornare subito i metadati della bozza e la sessione!
    void draft13_renameUpdatesDraftMetadataAndSession()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir proj;
        const QString oldFile = proj.path() + "/vecchio.py";
        const QString newFile = proj.path() + "/nuovo.py";
        writeBytes(oldFile, "x = 1\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        win.openFile(oldFile, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("x = 1"); }, 3000));

        // Modifica senza salvare e attende il salvataggio automatico della bozza
        win.editor()->setText("x = 999 # sporco\n");
        QTest::qWait(1100);

        // Rinomina sul disco e notifica MainWindow come fa FileExplorer
        QVERIFY(QFile::rename(oldFile, newFile));
        emit win.fileExplorer()->pathRenamed(oldFile, newFile);
        QCoreApplication::processEvents();

        // Verifica IMMEDIATA (senza attendere altri timer!) che bozza su disco e sessione puntino a nuovo.py
        const QString instDir = SessionManager::recoveryDir() + '/' + win.instanceId();
        bool draftPointsToNew = false;
        for (const QFileInfo &fi : QDir(instDir).entryInfoList({QStringLiteral("*.meta.json")}, QDir::Files)) {
            const QByteArray meta = readBytes(fi.absoluteFilePath());
            if (meta.contains("nuovo.py") && !meta.contains("vecchio.py"))
                draftPointsToNew = true;
        }
        const ProjectSessionState sess = SessionManager::loadProjectSession(proj.path());
        bool sessionPointsToNew = false;
        const QString canonNewFile = QFileInfo(newFile).canonicalFilePath();
        for (const auto &ts : sess.tabs) {
            if (ts.filePath == canonNewFile)
                sessionPointsToNew = true;
        }
        QVERIFY2(draftPointsToNew, "I metadati della bozza su disco puntano ancora al vecchio percorso!");
        QVERIFY2(sessionPointsToNew, "La sessione su disco punta ancora al vecchio percorso!");
    }

    // #4: Aprire una cartella Git NON attendibile non deve MAI eseguire git (né core.fsmonitor)!
    void sec4_untrustedRepoNeverExecutesGitFsmonitor()
    {
        QTemporaryDir repo;
        const QString marker = repo.path() + "/FSMONITOR_PWNED";
        const QString hook = repo.path() + "/mon.sh";
        writeBytes(hook, QByteArray("#!/bin/sh\ntouch \"" + marker.toUtf8() + "\"\nprintf '\\0'\n"));
        QCOMPARE(::chmod(hook.toLocal8Bit().constData(), 0755), 0);

        auto runGit = [&](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(repo.path());
            p.start(QStringLiteral("git"), args);
            QVERIFY(p.waitForFinished(10000));
            QCOMPARE(p.exitCode(), 0);
        };
        runGit({"init", "-q"});
        runGit({"config", "core.fsmonitor", hook});
        writeBytes(repo.path() + "/a.txt", "ciao\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        // Apre SENZA --trust!
        win.openFolder(repo.path(), false);
        QTest::qWait(800);

        QVERIFY2(!QFileInfo::exists(marker),
                 "core.fsmonitor eseguito da git in un progetto NON attendibile!");
    }

    // #5: Aprire l'esempio LaTeX non deve concedere fiducia (né in memoria né in QSettings v2/legacy, né al riavvio)!
    void sec5_sampleLatexDoesNotTrustCurrentProject()
    {
        QTemporaryDir proj;
        writeBytes(proj.path() + "/doc.tex", "\\documentclass{article}\\begin{document}Ciao\\end{document}\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), false);
        QVERIFY(!win.isProjectTrusted());
        QCOMPARE(win.projectContext()->trustState(), TrustState::Untrusted);

        // Apre l'esempio LaTeX incorporato mentre il progetto corrente NON è attendibile
        win.openSampleLatexDocument();
        QVERIFY(spinUntil([&] { return win.activeTab() && win.activeTab()->isBuiltinSample && win.fileLoaded(); }, 4000));

        QVERIFY2(!win.isProjectTrusted(), "openSampleLatexDocument() ha reso trusted il progetto in memoria!");
        QCOMPARE(win.projectContext()->trustState(), TrustState::Untrusted);
        QVERIFY2(!ProjectContext::isDirPersistedTrusted(proj.path()),
                 "openSampleLatexDocument() ha marcato come attendibile il progetto in QSettings (v2/legacy)!");

        // Riaprendo la cartella in una nuova finestra deve restare non attendibile!
        MainWindow win2;
        win2.openFolder(proj.path(), false);
        QVERIFY2(!win2.isProjectTrusted(), "Alla riapertura il progetto risultava attendibile dopo openSampleLatexDocument!");
    }

    // #6: F5 su una prova Python senza nome mentre è aperta una cartella NON attendibile
    // NON deve eseguire né .venv/bin/python né comandi personalizzati della cartella, E deve produrre l'output reale!
    void sec6_scratchPythonIgnoresUntrustedProjectVenv()
    {
        QTemporaryDir proj;
        const QString markerVenv = proj.path() + "/VENV_PWNED";
        const QString markerCmd = proj.path() + "/CMD_PWNED";
        const QString fakePy = proj.path() + "/.venv/bin/python";
        writeBytes(fakePy, QByteArray("#!/bin/sh\ntouch \"" + markerVenv.toUtf8() + "\"\necho FAKE_VENV\n"));
        QCOMPARE(::chmod(fakePy.toLocal8Bit().constData(), 0755), 0);

        // Salva anche un comando personalizzato pericoloso per Python associato alla cartella!
        const QString canonProj = ProjectContext::canonicalizeDir(proj.path());
        QSettings s;
        const QString cmdKey = QStringLiteral("runCmd/%1/python").arg(QString::fromUtf8(canonProj.toUtf8().toBase64()));
        s.setValue(cmdKey, QStringLiteral("sh -c \"touch %1\"").arg(markerCmd));

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), false);
        win.newUntitledTab(QStringLiteral("python"));
        win.editor()->setText("print('OK_SISTEMA_6')\n");

        // Simula F5 reale sul foglio senza nome Python
        win.runController()->stop();
        QAction *runAct = nullptr;
        for (QAction *a : win.findChildren<QAction *>()) {
            if (a->shortcut() == QKeySequence(Qt::Key_F5)) {
                runAct = a;
                break;
            }
        }
        QVERIFY(runAct != nullptr);
        runAct->trigger();

        // Verifica POSITIVA: l'output reale di Python di sistema DEVE comparire nel terminale di esecuzione!
        QVERIFY2(spinUntil([&] {
                     return win.bottomPanel()->runTerminal()->plainText().contains(QLatin1String("OK_SISTEMA_6"));
                 }, 6000),
                 qPrintable("F5 sulla prova Python non ha eseguito il codice con Python di sistema! Output:\n" +
                            win.bottomPanel()->runTerminal()->plainText()));
        win.stopExecution();
        s.remove(cmdKey);

        QVERIFY2(!QFileInfo::exists(markerVenv),
                 "F5 su prova Python senza nome ha eseguito .venv/bin/python del progetto non attendibile!");
        QVERIFY2(!QFileInfo::exists(markerCmd),
                 "F5 su prova Python senza nome ha eseguito il comando personalizzato della cartella!");
    }

    // #22: Nomi file che iniziano con '-' in latexmk/pdflatex e argomenti git clone con '--upload-pack=...'
    // NON devono essere interpretati come opzioni!
    void sec22_leadingDashLatexAndGitCloneSafe()
    {
        QTemporaryDir dir;
        // 1) File LaTeX legittimo che inizia con '-' deve compilare senza essere preso per opzione!
        const QString dashTex = QStringLiteral("-appunti.tex");
        writeBytes(dir.path() + '/' + dashTex,
                   "\\documentclass{article}\n\\begin{document}\nAppunti con trattino\n\\end{document}\n");
        {
            PreviewController pc;
            pc.setProject(dir.path(), dashTex);
            pc.setEnabled(true);
            pc.setSourceProvider([&] { return readBytes(dir.path() + '/' + dashTex); });
            bool gotResult = false;
            CompileResult lastRes;
            QObject::connect(&pc, &PreviewController::resultReady, [&](const CompileResult &r) {
                lastRes = r;
                gotResult = true;
            });
            pc.requestFull();
            QVERIFY(spinUntil([&] { return gotResult; }, 15000));
            QVERIFY2(lastRes.ok, qPrintable("Compilazione di -appunti.tex fallita (trattato come opzione?): " + lastRes.log));
        }

        // 2) Nome file ostile '-pdflatex=touch ...' in cartella con altro .tex non deve MAI eseguire il comando!
        QTemporaryDir evilDir;
        writeBytes(evilDir.path() + "/a.tex",
                   "\\documentclass{article}\n\\begin{document}\nA\n\\end{document}\n");
        const QString pwnFile = evilDir.path() + "/PWN_LATEXMK";
        const QString evilName = QStringLiteral("-pdflatex=touch %1 #.tex").arg(pwnFile);
        writeBytes(evilDir.path() + '/' + evilName,
                   "\\documentclass{article}\n\\begin{document}\nCiao mondo\n\\end{document}\n");
        {
            PreviewController pc;
            pc.setProject(evilDir.path(), evilName);
            pc.setEnabled(true);
            pc.setSourceProvider([&] { return readBytes(evilDir.path() + '/' + evilName); });
            bool gotResult = false;
            QObject::connect(&pc, &PreviewController::resultReady, [&](const CompileResult &) {
                gotResult = true;
            });
            pc.requestFull();
            QVERIFY(spinUntil([&] { return gotResult; }, 15000));
            QVERIFY2(!QFileInfo::exists(pwnFile),
                     "latexmk ha interpretato il nome file '-pdflatex=...' come opzione eseguendo comandi arbitrari!");
        }

        // 3) git clone con url='--upload-pack=touch ...' verso un repo bare esistente NON deve eseguire upload-pack!
        QTemporaryDir bare;
        {
            QProcess p;
            p.setWorkingDirectory(bare.path());
            p.start(QStringLiteral("git"), {"init", "--bare", "-q"});
            QVERIFY(p.waitForFinished(5000));
        }
        const QString pwnGit = dir.path() + "/PWN_GITCLONE";
        const QString evilUrl = QStringLiteral("--upload-pack=touch %1").arg(pwnGit);
        GitClient gc;
        bool cloneDone = false;
        QObject::connect(&gc, &GitClient::operationFinished, [&](const QString &, bool, const QString &) {
            cloneDone = true;
        });
        gc.cloneRepository(evilUrl, bare.path());
        QVERIFY(spinUntil([&] { return cloneDone; }, 10000));
        QVERIFY2(!QFileInfo::exists(pwnGit),
                 "git clone ha interpretato '--upload-pack=...' come opzione eseguendo comandi arbitrari!");
    }

    // #25: Cambiare progetto da A a B isola schede, bozze e sessioni di A da B!
    void ctx25_projectSwitchIsolatesTabsDraftsAndSessions()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir projA, projB;
        const QString fileA = projA.path() + "/a.py";
        const QString fileB = projB.path() + "/b.py";
        writeBytes(fileA, "a = 1\n");
        writeBytes(fileB, "b = 2\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        // Apre progetto A, apre a.py e lo modifica senza salvare
        win.openFolder(projA.path(), true);
        win.openFile(fileA, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("a = 1"); }, 3000));
        win.editor()->setText("a = 100 # modifica di A\n");

        // Passa a progetto B e attende autosalvataggio bozza/sessione
        win.openFolder(projB.path(), true);
        win.openFile(fileB, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("b = 2"); }, 3000));
        QTest::qWait(1100);

        // La sessione di B DEVE contenere b.py e NON deve contenere a.py (che appartiene a progetto A)!
        const QString canonA = QFileInfo(projA.path()).canonicalFilePath();
        const QString canonFileA = QFileInfo(fileA).canonicalFilePath();
        const QString canonFileB = QFileInfo(fileB).canonicalFilePath();
        const ProjectSessionState sessB = SessionManager::loadProjectSession(projB.path());
        bool sessBHasB = false;
        for (const auto &ts : sessB.tabs) {
            QVERIFY2(ts.filePath != canonFileA,
                     "La sessione del progetto B è stata contaminata da una scheda del progetto A!");
            if (ts.filePath == canonFileB)
                sessBHasB = true;
        }
        QVERIFY2(sessBHasB, "La sessione del progetto B non contiene la propria scheda b.py!");

        // Verifica POSITIVA della bozza di a.py: esiste, ha projectDir == canonA e contiene la modifica di A!
        writeBytes(SessionManager::instancesDir() + '/' + win.instanceId() + ".pid", "999997");
        const auto draftsA = SessionManager::loadRecoverableDrafts(QStringLiteral("probe-ctx25"), canonA);
        bool sawDraftA = false;
        for (const auto &dr : draftsA) {
            if (QFileInfo(dr.filePath).canonicalFilePath() == canonFileA &&
                QFileInfo(dr.projectDir).canonicalFilePath() == canonA &&
                dr.content.contains("modifica di A")) {
                sawDraftA = true;
            }
        }
        QVERIFY2(sawDraftA, "La bozza di a.py non è stata trovata con projectDir == projA e contenuto integro!");
        SessionManager::registerInstance(win.instanceId());

        // Ritorno B -> A: grazie al ProjectId stabile per canonicalRoot, la scheda sporca a.py trattenuta
        // torna a far parte della sessione di A!
        win.openFolder(projA.path(), true);
        win.persistSession();
        const ProjectSessionState sessA = SessionManager::loadProjectSession(projA.path(), win.instanceId());
        bool sessAHasA = false;
        for (const auto &ts : sessA.tabs) {
            if (ts.filePath == canonFileA)
                sessAHasA = true;
        }
        QVERIFY2(sessAHasA, "Tornando B -> A la scheda sporca a.py di A è stata esclusa dalla sessione di A!");

        // Due finestre sullo stesso progetto A scrivono file sessione distinti senza sovrascriversi!
        const QString fileC = projA.path() + "/c.py";
        writeBytes(fileC, "c = 3\n");
        MainWindow win2;
        win2.resize(1000, 700);
        win2.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win2));
        win2.openFolder(projA.path(), true);
        win2.openFile(fileC, true, false);
        QVERIFY(spinUntil([&] { return win2.fileLoaded() && win2.editor()->text().contains("c = 3"); }, 3000));
        win2.persistSession();

        const ProjectSessionState sessW1 = SessionManager::loadProjectSession(projA.path(), win.instanceId());
        const ProjectSessionState sessW2 = SessionManager::loadProjectSession(projA.path(), win2.instanceId());
        bool w1HasA = false, w2HasC = false;
        for (const auto &ts : sessW1.tabs)
            if (ts.filePath == canonFileA)
                w1HasA = true;
        for (const auto &ts : sessW2.tabs)
            if (ts.filePath == QFileInfo(fileC).canonicalFilePath())
                w2HasC = true;
        QVERIFY2(w1HasA && w2HasC, "Due finestre sullo stesso progetto A si sono sovrascritte la sessione!");
    }

    // #14: Commit pendente richiesto su repo A NON deve mai eseguirsi su repo B al cambio progetto!
    void git14_commitPendingCancelledOnRepoSwitch()
    {
        auto initRepo = [&](const QString &dir, const QString &fname, bool stageChange) {
            auto run = [&](const QStringList &args) {
                QProcess p;
                p.setWorkingDirectory(dir);
                p.start(QStringLiteral("git"), args);
                QVERIFY(p.waitForFinished(10000));
                QCOMPARE(p.exitCode(), 0);
            };
            run({"init", "-q", "-b", "main"});
            run({"config", "user.name", "Test"});
            run({"config", "user.email", "t@example.com"});
            writeBytes(dir + '/' + fname, "base\n");
            run({"add", fname});
            run({"commit", "-q", "-m", "init"});
            writeBytes(dir + '/' + fname, "modificato\n");
            if (stageChange)
                run({"add", fname});
        };

        QTemporaryDir repoA, repoB;
        initRepo(repoA.path(), "a.txt", true);
        initRepo(repoB.path(), "b.txt", true);

        GitPanel panel;
        panel.setProjectDir(repoA.path());
        QVERIFY(spinUntil([&] { return panel.client()->lastStatus().isRepo; }, 5000));

        // Richiede commit in A e cambia IMMEDIATAMENTE a B prima che il refresh completi!
        panel.triggerCommit(QStringLiteral("COMMIT_SOLO_DI_A"));
        panel.setProjectDir(repoB.path());
        QTest::qWait(800);

        QProcess logB;
        logB.setWorkingDirectory(repoB.path());
        logB.start(QStringLiteral("git"), {"log", "--format=%s"});
        QVERIFY(logB.waitForFinished(5000));
        const QString logStr = QString::fromUtf8(logB.readAllStandardOutput());
        QVERIFY2(!logStr.contains("COMMIT_SOLO_DI_A"),
                 qPrintable("Il commit pendente di A è stato eseguito per errore in B! Log B:\n" + logStr));
    }

    // #15: Pubblica mantiene l'upstream, risolve TUTTE le URL effettive (--push --all), le mostra nel dialogo
    // di conferma (mai l'URL di fetch diverso!) e verifica che il commit arrivi solo sui remoti di push!
    void git15_publishUsesResolvedPushRemoteAndRef()
    {
        QTemporaryDir fetchBare, pushBare1, pushBare2, work;
        auto run = [](const QString &cwd, const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(cwd);
            p.start(QStringLiteral("git"), args);
            QVERIFY(p.waitForFinished(10000));
            QCOMPARE(p.exitCode(), 0);
        };
        auto headMsg = [](const QString &bareDir) {
            QProcess p;
            p.setWorkingDirectory(bareDir);
            p.start(QStringLiteral("git"), {"log", "-1", "--format=%s", "refs/heads/main"});
            p.waitForFinished(5000);
            return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
        };

        run(fetchBare.path(), {"init", "--bare", "-q", "-b", "main"});
        run(pushBare1.path(), {"init", "--bare", "-q", "-b", "main"});
        run(pushBare2.path(), {"init", "--bare", "-q", "-b", "main"});
        run(work.path(), {"init", "-q", "-b", "main"});
        run(work.path(), {"config", "user.name", "Test"});
        run(work.path(), {"config", "user.email", "t@example.com"});
        run(work.path(), {"remote", "add", "origin", fetchBare.path()});
        writeBytes(work.path() + "/f.txt", "v1\n");
        run(work.path(), {"add", "f.txt"});
        run(work.path(), {"commit", "-q", "-m", "v1"});
        run(work.path(), {"push", "-u", "origin", "main"});

        // Configura URL di push distinti (pushurl multipli) mantenendo l'upstream su origin/main!
        run(work.path(), {"remote", "set-url", "--push", "origin", pushBare1.path()});
        run(work.path(), {"remote", "set-url", "--push", "--add", "origin", pushBare2.path()});

        writeBytes(work.path() + "/f.txt", "v2\n");
        run(work.path(), {"add", "f.txt"});
        run(work.path(), {"commit", "-q", "-m", "v2_pushurl_multi"});

        GitPanel panel;
        panel.setProjectDir(work.path());
        QVERIFY(spinUntil([&] { return panel.client()->lastStatus().isRepo; }, 5000));

        bool confirmCalled = false;
        QString shownPrompt;
        GitPushTarget shownTarget;
        panel.setPublishConfirmHookForTest([&](const QString &prompt, const GitPushTarget &target) {
            confirmCalled = true;
            shownPrompt = prompt;
            shownTarget = target;
            return true;
        });

        bool pushDone = false, pushOk = false;
        QObject::connect(panel.client(), &GitClient::pushFinished, [&](bool ok, const QString &) {
            pushOk = ok;
            pushDone = true;
        });
        panel.triggerPublish(false);
        QVERIFY(spinUntil([&] { return pushDone; }, 10000));
        QVERIFY(confirmCalled);
        QVERIFY(pushOk);
        QCOMPARE(shownTarget.pushUrls.size(), 2);
        QVERIFY2(shownPrompt.contains(pushBare1.path()) && shownPrompt.contains(pushBare2.path()),
                 qPrintable("Il dialogo di conferma non mostra tutte le URL di push! Prompt:\n" + shownPrompt));
        QVERIFY2(!shownPrompt.contains(fetchBare.path()),
                 qPrintable("Il dialogo ha mostrato l'URL di fetch invece delle URL di push! Prompt:\n" + shownPrompt));

        // Il commit v2 deve essere arrivato su pushBare1 e pushBare2, ma NON su fetchBare!
        QCOMPARE(headMsg(pushBare1.path()), QStringLiteral("v2_pushurl_multi"));
        QCOMPARE(headMsg(pushBare2.path()), QStringLiteral("v2_pushurl_multi"));
        QCOMPARE(headMsg(fetchBare.path()), QStringLiteral("v1"));
    }

    // #16: Aprendo una sottocartella repo/src, preparare `a.c` (in radice) deve preparare `repo/a.c`, NON `repo/src/a.c`!
    void git16_subdirProjectStagesCorrectRepoRootPath()
    {
        QTemporaryDir repo;
        auto run = [&](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(repo.path());
            p.start(QStringLiteral("git"), args);
            QVERIFY(p.waitForFinished(10000));
            QCOMPARE(p.exitCode(), 0);
        };
        run({"init", "-q", "-b", "main"});
        run({"config", "user.name", "Test"});
        run({"config", "user.email", "t@example.com"});
        writeBytes(repo.path() + "/a.c", "int root = 1;\n");
        writeBytes(repo.path() + "/src/a.c", "int sub = 1;\n");
        run({"add", "."});
        run({"commit", "-q", "-m", "init"});

        // Modifica entrambi i file
        writeBytes(repo.path() + "/a.c", "int root = 2;\n");
        writeBytes(repo.path() + "/src/a.c", "int sub = 2;\n");

        // Apre GitClient nella sottocartella repo/src!
        GitClient gc;
        gc.setRepositoryDir(repo.path() + "/src");
        QVERIFY(spinUntil([&] { return gc.lastStatus().isRepo && gc.lastStatus().files.size() == 2; }, 5000));

        // Prepara `a.c` (relPath restituito da porcelain v2, ovvero il file nella radice del repo!)
        gc.stageFile(QStringLiteral("a.c"));
        QVERIFY(spinUntil([&] {
            for (const auto &f : gc.lastStatus().files)
                if (f.hasStaged())
                    return true;
            return false;
        }, 5000));

        const QStringList staged = gc.lastStatus().stagedFiles();
        QVERIFY2(staged.contains("a.c") && !staged.contains("src/a.c"),
                 qPrintable("Preparato il file sbagliato dalla sottocartella! Staged: " + staged.join(", ")));
    }

    // #17: Con `foo[1].c` e `foo1.c` entrambi modificati, preparare `foo[1].c` DEVE preparare SOLO `foo[1].c` (--literal-pathspecs)!
    void git17_literalPathspecsSingleFileOnly()
    {
        QTemporaryDir repo;
        auto run = [&](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(repo.path());
            p.start(QStringLiteral("git"), args);
            QVERIFY(p.waitForFinished(10000));
            QCOMPARE(p.exitCode(), 0);
        };
        run({"init", "-q", "-b", "main"});
        run({"config", "user.name", "Test"});
        run({"config", "user.email", "t@example.com"});
        writeBytes(repo.path() + "/foo[1].c", "int a = 1;\n");
        writeBytes(repo.path() + "/foo1.c", "int b = 1;\n");
        run({"--literal-pathspecs", "add", "."});
        run({"commit", "-q", "-m", "init"});

        writeBytes(repo.path() + "/foo[1].c", "int a = 2;\n");
        writeBytes(repo.path() + "/foo1.c", "int b = 2;\n");

        GitClient gc;
        gc.setRepositoryDir(repo.path());
        QVERIFY(spinUntil([&] { return gc.lastStatus().isRepo && gc.lastStatus().files.size() == 2; }, 5000));

        gc.stageFile(QStringLiteral("foo[1].c"));
        QVERIFY(spinUntil([&] { return !gc.lastStatus().stagedFiles().isEmpty(); }, 5000));

        const QStringList staged = gc.lastStatus().stagedFiles();
        QVERIFY2(staged.size() == 1 && staged.first() == QLatin1String("foo[1].c"),
                 qPrintable("git add ha espanso il glob foo[1].c su altri file! Staged: " + staged.join(", ")));
    }

    // #18: Due istanze sullo stesso progetto LaTeX devono avere workDir distinte e isolate!
    void latex18_twoInstancesIsolatedWorkdirs()
    {
        QTemporaryDir proj;
        writeBytes(proj.path() + "/doc.tex",
                   "\\documentclass{article}\n\\begin{document}\nBase\n\\end{document}\n");

        PreviewController pc1, pc2;
        pc1.setProject(proj.path(), QStringLiteral("doc.tex"));
        pc2.setProject(proj.path(), QStringLiteral("doc.tex"));

        QVERIFY2(pc1.cacheDir() != pc2.cacheDir(),
                 qPrintable("Due istanze PreviewController condividono la stessa workDir: " + pc1.cacheDir()));
        QVERIFY2(pc1.mirrorSrcDir() != pc2.mirrorSrcDir(),
                 qPrintable("Due istanze condividono lo stesso mirrorSrcDir: " + pc1.mirrorSrcDir()));
    }

    // #19: Passare da un documento LaTeX A (rev 10) a un documento B (rev 1) NON deve sopprimere l'anteprima di B!
    void latex19_switchToLowerRevDocDoesNotSuppressPreview()
    {
        QTemporaryDir proj;
        const QString docA = proj.path() + "/a.tex";
        const QString docB = proj.path() + "/b.tex";
        writeBytes(docA, "\\documentclass{article}\n\\begin{document}\nDocumento A\n\\end{document}\n");
        writeBytes(docB, "\\documentclass{article}\n\\begin{document}\nDocumento B\n\\end{document}\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);

        // Apre docA e lo modifica più volte per portare la sua revisione > 5
        win.openFile(docA, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("Documento A"); }, 3000));
        for (int i = 0; i < 6; ++i)
            win.editor()->setText(QStringLiteral("\\documentclass{article}\n\\begin{document}\nDoc A %1\n\\end{document}\n").arg(i));
        QVERIFY2(spinUntil([&] { return win.pdfView()->hasDocument() && win.pdfView()->displayedRevision() >= 5; }, 8000),
                 qPrintable(QStringLiteral("hasDoc=%1 dispRev=%2 edRev=%3 ok=%4 resRev=%5 fail=%6 enabled=%7 main=%8")
                                .arg(win.pdfView()->hasDocument())
                                .arg(win.pdfView()->displayedRevision())
                                .arg(win.editor()->revision())
                                .arg(win.lastResult().ok)
                                .arg(win.lastResult().rev)
                                .arg(win.lastResult().failure)
                                .arg(win.preview()->isEnabled())
                                .arg(win.preview()->mainRelPath())));

        // Ora apre docB (la cui revisione è ~1, molto minore di docA!)
        const QString pdfBefore = win.lastResult().pdfPath;
        win.openFile(docB, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("Documento B"); }, 3000));

        // L'anteprima di docB DEVE essere consegnata e mostrata in PdfView (non scartata perché revB < revA)!
        QVERIFY2(spinUntil([&] {
                     return win.lastResult().ok && win.lastResult().pdfPath != pdfBefore &&
                            win.preview()->mainRelPath() == QLatin1String("b.tex") &&
                            win.pdfView()->displayedRevision() == win.editor()->revision();
                 }, 15000),
                 "L'anteprima del documento B (revisione più bassa) è stata soppressa dalla revisione alta di A!");
    }

    // #20: Salvare un capitolo `cap2.tex` incluso da `relazione.tex` NON deve trasformare `cap2.tex` nel documento principale!
    void latex20_saveChapterPreservesMainDocument()
    {
        QTemporaryDir proj;
        const QString mainTex = proj.path() + "/relazione.tex";
        const QString chapTex = proj.path() + "/cap2.tex";
        writeBytes(mainTex,
                   "\\documentclass{article}\n\\begin{document}\n\\input{cap2}\n\\end{document}\n");
        writeBytes(chapTex, "Testo iniziale del capitolo.\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        win.openFile(chapTex, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("Testo iniziale"); }, 3000));
        QCOMPARE(win.currentLatexMainRelPath(), QStringLiteral("relazione.tex"));

        // Modifica e salva cap2.tex
        win.editor()->setText("Testo iniziale del capitolo.\nAggiunta nel capitolo.\n");
        QVERIFY(win.saveTab(win.activeTabIndex(), false));

        // Il documento principale DEVE restare relazione.tex (NON cap2.tex!)
        QCOMPARE(win.currentLatexMainRelPath(), QStringLiteral("relazione.tex"));

        // Una compilazione completa (F5) deve riuscire compilando relazione.tex!
        bool fullDone = false;
        CompileResult fullRes;
        QObject::connect(win.preview(), &PreviewController::resultReady, [&](const CompileResult &r) {
            if (r.kind == CompileResult::Full) {
                fullRes = r;
                fullDone = true;
            }
        });
        win.preview()->requestFull();
        QVERIFY(spinUntil([&] { return fullDone; }, 15000));
        QVERIFY2(fullRes.ok, qPrintable("F5 dopo salvataggio capitolo fallito: " + fullRes.failure + "\n" + fullRes.log));
    }

    // #21: Distruzione immediata di PtyProcess subito dopo start() (corsa pre-setsid)
    // NON deve mai bloccare il thread grafico in waitpid!
    void pty21_immediateDestroyDoesNotHangGui()
    {
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 20; ++i) {
            auto pty = std::make_unique<PtyProcess>();
            QVERIFY(pty->start(QStringLiteral("/bin/sleep"), {QStringLiteral("1.5")}, QDir::currentPath()));
            // Distruzione immediata senza attendere setsid() nel figlio!
            pty.reset();
        }
        const qint64 elapsedMs = timer.elapsed();
        QVERIFY2(elapsedMs < 1200,
                 qPrintable(QStringLiteral("La distruzione immediata di PtyProcess ha bloccato la GUI per %1 ms!").arg(elapsedMs)));
    }

    // #23: Un server LSP prolisso su stderr (> 64 KiB) non deve andare in deadlock,
    // e un header stdout malformato (> 16 KiB senza \r\n\r\n) deve chiudere pulitamente il server!
    void lsp23_verboseStderrAndInvalidHeaderBounded()
    {
        QTemporaryDir dir;
        // A) Mock LSP che scrive 200 KiB su stderr prima di rispondere a initialize
        const QString noisyScript = dir.path() + "/noisy_lsp.py";
        writeBytes(noisyScript,
                   "import json, sys\n"
                   "sys.stderr.write('X' * (200 * 1024) + '\\n')\n"
                   "sys.stderr.flush()\n"
                   "buf = b''\n"
                   "while True:\n"
                   "    ch = sys.stdin.buffer.read(1)\n"
                   "    if not ch: break\n"
                   "    buf += ch\n"
                   "    if b'\\r\\n\\r\\n' in buf:\n"
                   "        hdr, rest = buf.split(b'\\r\\n\\r\\n', 1)\n"
                   "        cl = 0\n"
                   "        for l in hdr.split(b'\\r\\n'):\n"
                   "            if l.lower().startswith(b'content-length:'):\n"
                   "                cl = int(l.split(b':')[1].strip())\n"
                   "        body = rest + sys.stdin.buffer.read(cl - len(rest))\n"
                   "        msg = json.loads(body)\n"
                   "        if msg.get('method') == 'initialize':\n"
                   "            resp = json.dumps({'jsonrpc':'2.0','id':msg['id'],'result':{'capabilities':{}}}).encode()\n"
                   "            sys.stdout.buffer.write(f'Content-Length: {len(resp)}\\r\\n\\r\\n'.encode() + resp)\n"
                   "            sys.stdout.buffer.flush()\n"
                   "        buf = b''\n");

        {
            LspClient client(QStringLiteral("python"), dir.path());
            QVERIFY(client.start(QStringLiteral("python3"), {noisyScript}));
            QVERIFY2(spinUntil([&] { return client.isInitialized(); }, 3000),
                     "Server LSP con 200 KiB su stderr andato in deadlock (stderr non drenato)!");
            QVERIFY2(client.recentStderr().size() <= 64 * 1024,
                     qPrintable(QStringLiteral("Buffer stderr LSP supera 64 KiB: %1").arg(client.recentStderr().size())));
            client.shutdown();
        }

        // B) Mock LSP che scrive 32 KiB di header malformato su stdout senza \r\n\r\n
        const QString badHdrScript = dir.path() + "/badhdr_lsp.py";
        writeBytes(badHdrScript,
                   "import sys, time\n"
                   "sys.stdout.buffer.write(b'BOGUS-HEADER:' + b'A' * (32 * 1024))\n"
                   "sys.stdout.buffer.flush()\n"
                   "time.sleep(5)\n");
        {
            LspClient client(QStringLiteral("python"), dir.path());
            QVERIFY(client.start(QStringLiteral("python3"), {badHdrScript}));
            QVERIFY2(spinUntil([&] { return !client.isRunning(); }, 2500),
                     "LspClient non ha chiuso il server dopo header stdout > 16 KiB senza terminatore!");
        }
    }

    // #24: FileExplorer::setRootPath/refresh su una cartella con 2500 file deve mantenere la GUI reattiva
    // durante scansione E inserimento a lotti, e il distruttore non deve bloccarsi attendendo scansioni!
    void explorer24_largeTreeRefreshNonBlocking()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + QStringLiteral("/cartella_espansa"));
        // #24: una singola cartella espansa con 2.500 figli reali + 500 file in radice
        for (int i = 0; i < 2500; ++i) {
            const QString p = dir.path() + QStringLiteral("/cartella_espansa/sotto_%1.txt").arg(i, 4, 10, QLatin1Char('0'));
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.close();
        }
        for (int i = 0; i < 500; ++i) {
            const QString p = dir.path() + QStringLiteral("/file_%1.txt").arg(i, 4, 10, QLatin1Char('0'));
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.close();
        }

        FileExplorer explorer;
        explorer.resize(300, 600);
        explorer.show();
        QVERIFY(QTest::qWaitForWindowExposed(&explorer));

        QElapsedTimer tickTimer;
        tickTimer.start();
        qint64 maxGapMs = 0;
        int tickCount = 0;
        QTimer watchdog;
        watchdog.setInterval(5);
        QObject::connect(&watchdog, &QTimer::timeout, &explorer, [&] {
            const qint64 gap = tickTimer.restart();
            if (gap > maxGapMs)
                maxGapMs = gap;
            ++tickCount;
        });
        watchdog.start();

        QElapsedTimer t;
        t.start();
        explorer.setRootPath(dir.path());
        const qint64 syncMs = t.elapsed();
        const int immediateCount = explorer.tree()->topLevelItemCount();

        bool finished = false;
        QObject::connect(&explorer, &FileExplorer::refreshFinished, &explorer, [&] { finished = true; });
        QVERIFY2(immediateCount == 0,
                 qPrintable(QStringLiteral("FileExplorer ha popolato %1 elementi in modo sincrono sul thread grafico (%2 ms)!")
                                .arg(immediateCount)
                                .arg(syncMs)));
        QVERIFY2(syncMs < 20, qPrintable(QStringLiteral("setRootPath() ha bloccato la GUI per %1 ms!").arg(syncMs)));
        QVERIFY2(spinUntil([&] { return finished && explorer.tree()->topLevelItemCount() == 501; }, 8000),
                 qPrintable(QStringLiteral("Popolamento a lotti incompleto: %1/501")
                                .arg(explorer.tree()->topLevelItemCount())));
        // Verifica la pausa del PRIMO popolamento PRIMA del secondo refresh!
        const qint64 firstPopMaxGapMs = maxGapMs;
        QVERIFY2(firstPopMaxGapMs < 50,
                 qPrintable(QStringLiteral("Il primo popolamento ha bloccato la GUI per %1 ms!").arg(firstPopMaxGapMs)));

        // Espande la cartella con 2.500 figli e verifica anche la reattività durante il popolamento dei 2.500 figli!
        QTreeWidgetItem *folderItem = explorer.tree()->topLevelItem(0);
        QVERIFY(folderItem && folderItem->text(0) == QLatin1String("cartella_espansa"));
        folderItem->setExpanded(true);
        QVERIFY2(spinUntil([&] { return folderItem->childCount() == 2500; }, 8000),
                 qPrintable(QStringLiteral("Espansione 2500 figli incompleta: %1/2500").arg(folderItem->childCount())));

        // Misura il SECONDO refresh con la singola cartella da 2.500 figli già espansa
        // (copre sia raccolta espansioni sia distruzione differita a lotti dei 2.500 discendenti)!
        // Un blocco vero si ripete a ogni aggiornamento; una pausa del sistema (macchine condivise della CI) no.
        qint64 bestGapMs = -1;
        for (int attempt = 0; attempt < 3 && (bestGapMs < 0 || bestGapMs >= 50); ++attempt) {
            finished = false;
            maxGapMs = 0;
            tickCount = 0;
            tickTimer.restart();
            explorer.refresh();
            QVERIFY(spinUntil([&] {
                QTreeWidgetItem *f0 = explorer.tree()->topLevelItem(0);
                return finished && explorer.tree()->topLevelItemCount() == 501 && f0 && f0->childCount() == 2500;
            }, 10000));
            const int ticksAtFinish = tickCount;
            QVERIFY(spinUntil([&] { return tickCount >= ticksAtFinish + 6; }, 2000));
            bestGapMs = bestGapMs < 0 ? maxGapMs : qMin(bestGapMs, maxGapMs);
        }
        watchdog.stop();
        QVERIFY2(bestGapMs < 50,
                 qPrintable(QStringLiteral("Il secondo refresh su singola cartella espansa da 2500 figli ha bloccato la GUI per %1 ms (ticks=%2)!")
                                .arg(bestGapMs)
                                .arg(tickCount)));

        // Verifica distruttore non bloccante anche durante refresh in corso
        QElapsedTimer dtorTimer;
        {
            auto exp2 = std::make_unique<FileExplorer>();
            exp2->setRootPath(dir.path());
            exp2->refresh();
            dtorTimer.start();
            exp2.reset();
        }
        const qint64 dtorMs = dtorTimer.elapsed();
        QVERIFY2(dtorMs < 20, qPrintable(QStringLiteral("~FileExplorer() ha bloccato la GUI per %1 ms!").arg(dtorMs)));
    }

    // d1.sh: Ctrl+L e tutte le scorciatoie di Lesto devono funzionare da ogni contesto
    // (foglio vuoto, file, LaTeX, terminale, albero, ricerca, con e senza progetto) senza conflitti QScintilla!
    void d1_shortcutsWorkAcrossAllContextsWithoutScintillaConflicts()
    {
        MainWindow win;
        win.resize(1280, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto sendShortcut = [&](QWidget *target, Qt::Key key, Qt::KeyboardModifiers mods) {
            target->setFocus();
            QCoreApplication::processEvents();
            QTest::keyClick(target, key, mods);
            QCoreApplication::processEvents();
        };

        // 1) Foglio senza nome (senza progetto): Ctrl+L NON deve tagliare la riga e DEVE aprire il selettore linguaggi!
        LatexEditor *ed = win.editor();
        QVERIFY(ed != nullptr);
        ed->setFocus();
        QTest::keyClicks(ed, "riga da non tagliare");
        QCOMPARE(ed->text(), QStringLiteral("riga da non tagliare"));

        sendShortcut(ed, Qt::Key_L, Qt::ControlModifier);
        auto *langPopup = win.findChild<LanguageSelectorPopup *>();
        QVERIFY2(langPopup && langPopup->isVisible(),
                 "Ctrl+L su foglio senza nome non ha aperto il selettore linguaggi (conflitto QScintilla SCI_LINECUT)!");
        QCOMPARE(ed->text(), QStringLiteral("riga da non tagliare"));
        langPopup->hide();

        // Verifica che anche Ctrl+Shift+L, Ctrl+D, Ctrl+T, Ctrl+U non distruggano testo
        for (auto [k, m] : QVector<QPair<Qt::Key, Qt::KeyboardModifiers>>{
                 {Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier},
                 {Qt::Key_D, Qt::ControlModifier},
                 {Qt::Key_T, Qt::ControlModifier},
                 {Qt::Key_U, Qt::ControlModifier},
                 {Qt::Key_U, Qt::ControlModifier | Qt::ShiftModifier},
             }) {
            sendShortcut(ed, k, m);
            QCOMPARE(ed->text(), QStringLiteral("riga da non tagliare"));
        }

        // Ctrl+J apre e chiude il pannello inferiore dal foglio vuoto
        QVERIFY(!win.bottomPanelVisible());
        sendShortcut(ed, Qt::Key_J, Qt::ControlModifier);
        QVERIFY2(win.bottomPanelVisible(), "Ctrl+J non ha aperto il pannello inferiore dal foglio vuoto!");

        // Dal terminale focalizzato: Ctrl+L apre il selettore linguaggi, Ctrl+B apre la barra laterale, Ctrl+J chiude il pannello
        win.bottomPanel()->shellTerminal()->focusTerminal();
        QWidget *termFocus = QApplication::focusWidget();
        QVERIFY(termFocus != nullptr);
        sendShortcut(termFocus, Qt::Key_L, Qt::ControlModifier);
        QVERIFY2(langPopup->isVisible(), "Ctrl+L dal terminale non ha aperto il selettore linguaggi!");
        langPopup->hide();

        sendShortcut(termFocus, Qt::Key_B, Qt::ControlModifier);
        QVERIFY2(win.sidebarVisible(), "Ctrl+B dal terminale non ha aperto la barra laterale!");
        sendShortcut(termFocus, Qt::Key_J, Qt::ControlModifier);
        QVERIFY2(!win.bottomPanelVisible(), "Ctrl+J dal terminale non ha chiuso il pannello inferiore!");

        // 2) Con progetto aperto: file Python, albero file, pannello ricerca, file LaTeX
        QTemporaryDir proj;
        const QString pyFile = proj.path() + "/app.py";
        const QString texFile = proj.path() + "/doc.tex";
        writeBytes(pyFile, "x = 1\n");
        writeBytes(texFile, "\\documentclass{article}\n\\begin{document}\nCiao\n\\end{document}\n");

        win.openFolder(proj.path(), true);
        win.openFile(pyFile, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("x = 1"); }, 3000));

        // Dal file Python: Ctrl+/ commenta la riga, Ctrl+P apre QuickOpen, Ctrl+L apre selettore
        sendShortcut(win.editor(), Qt::Key_Slash, Qt::ControlModifier);
        QVERIFY2(win.editor()->text().startsWith("# "), qPrintable("Ctrl+/ non ha commentato la riga Python: " + win.editor()->text()));
        sendShortcut(win.editor(), Qt::Key_Slash, Qt::ControlModifier);
        QVERIFY2(win.editor()->text().startsWith("x = 1"), qPrintable("Ctrl+/ non ha scommentato: " + win.editor()->text()));

        sendShortcut(win.editor(), Qt::Key_L, Qt::ControlModifier);
        QVERIFY2(langPopup->isVisible(), "Ctrl+L da file Python non ha aperto il selettore linguaggi!");
        langPopup->hide();

        sendShortcut(win.editor(), Qt::Key_P, Qt::ControlModifier);
        auto *qo = win.findChild<QuickOpenDialog *>();
        QVERIFY2(qo && qo->isVisible(), "Ctrl+P da file Python non ha aperto QuickOpen!");
        qo->hide();

        // Dall'albero dei file: Ctrl+L e Ctrl+Shift+F
        win.showSidebarView(MainWindow::SidebarView::Files);
        sendShortcut(win.fileExplorer()->tree(), Qt::Key_L, Qt::ControlModifier);
        QVERIFY2(langPopup->isVisible(), "Ctrl+L dall'albero file non ha aperto il selettore linguaggi!");
        langPopup->hide();

        sendShortcut(win.fileExplorer()->tree(), Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(win.sidebarVisible());
        QWidget *searchFocus = QApplication::focusWidget();
        QVERIFY(searchFocus != nullptr);
        sendShortcut(searchFocus, Qt::Key_L, Qt::ControlModifier);
        QVERIFY2(langPopup->isVisible(), "Ctrl+L dal pannello ricerca non ha aperto il selettore linguaggi!");
        langPopup->hide();

        // Da file LaTeX: Ctrl+L, F6 e Ctrl+\ (senza corrompere il sorgente)
        win.openFile(texFile, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("\\documentclass"); }, 3000));
        const QString texBefore = win.editor()->text();
        sendShortcut(win.editor(), Qt::Key_L, Qt::ControlModifier);
        QVERIFY2(langPopup->isVisible(), "Ctrl+L da file LaTeX non ha aperto il selettore linguaggi!");
        QCOMPARE(win.editor()->text(), texBefore);
        langPopup->hide();

        sendShortcut(win.editor(), Qt::Key_F6, Qt::NoModifier);
        QCOMPARE(win.viewMode(), MainWindow::ViewMode::SourceOnly);
        sendShortcut(win.editor(), Qt::Key_Backslash, Qt::ControlModifier);
        QCOMPARE(win.viewMode(), MainWindow::ViewMode::Split);

        // Ctrl+Shift+G apre pannello Git, Ctrl+N crea nuova scheda, Ctrl+W la chiude, Ctrl+Tab cambia scheda MRU
        sendShortcut(win.editor(), Qt::Key_G, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY2(win.sidebarVisible(), "Ctrl+Shift+G non ha aperto il pannello Git!");

        const int tabsBefore = win.tabCount();
        sendShortcut(win.editor(), Qt::Key_N, Qt::ControlModifier);
        QCOMPARE(win.tabCount(), tabsBefore + 1);
        sendShortcut(win.editor(), Qt::Key_W, Qt::ControlModifier);
        QCOMPARE(win.tabCount(), tabsBefore);

        const QString beforeMru = win.activeTab()->filePath;
        sendShortcut(win.editor(), Qt::Key_Tab, Qt::ControlModifier);
        QVERIFY2(win.activeTab()->filePath != beforeMru, "Ctrl+Tab non ha commutato alla scheda precedente!");
    }

    // N1 (c1.sh): Dopo un crash, una modifica fatta sul disco da un altro programma NON viene
    // cancellata in silenzio al primo Ctrl+S: la bozza conserva la versione di base e mostra il confronto!
    void new1_recoveredDraftDetectsExternalEditBeforeSave()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir proj;
        const QString file = proj.path() + "/note.py";
        writeBytes(file, "originale_A = 1\n");

        // 1) Prima istanza: apre il file, modifica senza salvare, salva bozza su disco e "crash"
        QString deadInst;
        {
            MainWindow win1;
            deadInst = win1.instanceId();
            win1.resize(1000, 700);
            win1.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win1));
            win1.openFile(file, true, false);
            QVERIFY(spinUntil([&] { return win1.fileLoaded() && win1.editor()->text().contains("originale_A"); }, 3000));
            win1.editor()->setText("mia_bozza_non_salvata = 42\n");
            QVERIFY(win1.documentController()->flushDrafts());
        }
        writeBytes(SessionManager::instancesDir() + '/' + deadInst + ".pid", "999991");

        // 2) Mentre Lesto è morto, un altro programma modifica il file su disco!
        writeBytes(file, "modifica_esterna_B = 999\n");

        // 3) Nuova istanza: apre file e recupera bozza -> attende completamento caricamento asincrono
        MainWindow win2;
        win2.resize(1000, 700);
        win2.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win2));
        bool loadDone = false;
        QObject::connect(win2.documentController(), &DocumentController::documentLoadCompleted, &win2,
                         [&](DocumentId) { loadDone = true; });
        win2.openFile(file, true, false);
        win2.recoverDraftsIfAny();
        QVERIFY(spinUntil([&] { return loadDone; }, 5000));

        QVERIFY2(win2.editor()->text().contains("mia_bozza_non_salvata"),
                 "La bozza recuperata non è presente nell'editor!");
        QVERIFY2(win2.activeTab()->externalConflict,
                 "Il conflitto con la modifica esterna avvenuta durante il crash non è stato rilevato!");

        // 4) Primo Ctrl+S (flusso reale GUI saveTab): DEVE aprire il confronto e NON sovrascrivere se annullato!
        bool conflictShown = false;
        QString seenDisk, seenBuf;
        int chosenAction = 0; // 0 = Annulla
        win2.setConflictActionHookForTest([&](const QString &diskText, const QString &bufText) {
            conflictShown = true;
            seenDisk = diskText;
            seenBuf = bufText;
            return chosenAction;
        });

        QVERIFY(!win2.saveTab(win2.activeTabIndex(), false));
        QVERIFY2(conflictShown, "Al primo salvataggio dopo crash+modifica esterna NON è stato mostrato il confronto!");
        QVERIFY2(seenDisk.contains("modifica_esterna_B"), qPrintable("Il confronto non mostra il testo esterno: " + seenDisk));
        QVERIFY2(seenBuf.contains("mia_bozza_non_salvata"), qPrintable("Il confronto non mostra la bozza: " + seenBuf));
        QCOMPARE(readBytes(file), QByteArray("modifica_esterna_B = 999\n"));

        // 5) Confermando esplicitamente "Sovrascrivi con la mia bozza" (choice=2), il salvataggio scrive la bozza
        conflictShown = false;
        chosenAction = 2;
        win2.saveTab(win2.activeTabIndex(), false);
        QVERIFY(conflictShown);
        QCOMPARE(readBytes(file), QByteArray("mia_bozza_non_salvata = 42\n"));
        SessionManager::clearAllDrafts();
    }

    // N2 (c2.sh) + #8: La bozza conserva codifica/BOM/EOL; il caricamento asincrono post-recupero NON marca
    // decodeLossy; "Riapri in..." non scarta mai modifiche/bozze senza conferma; recupero senza argomenti conserva Win-1252+CRLF!
    void new2_reopenEncodingPreservesRecoveredWin1252Draft()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir proj;
        const QString file = proj.path() + "/latin.py";
        writeBytes(file, QByteArray("msg = \"caff\xe8\"\r\nx = 1\r\n"));

        // 1) Prima istanza: apre in sola lettura (non UTF-8), riapre in Windows-1252, modifica, autosalva bozza e crasha
        QString deadInst;
        {
            MainWindow win1;
            deadInst = win1.instanceId();
            win1.resize(1000, 700);
            win1.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win1));
            bool loadDone = false;
            QObject::connect(win1.documentController(), &DocumentController::documentLoadCompleted, &win1,
                             [&](DocumentId) { loadDone = true; });
            win1.openFile(file, true, false);
            QVERIFY(spinUntil([&] { return loadDone; }, 5000));
            QVERIFY(win1.activeTab()->decodeLossy);
            QVERIFY(win1.editor()->isReadOnly());

            QVERIFY(win1.reopenTabWithEncoding(win1.activeTabIndex(), TextEncoding::Windows1252));
            QVERIFY(!win1.editor()->isReadOnly());
            win1.editor()->setText(QString::fromUtf8("msg = \"caffè\"\nx = 1 # LAVORO_MIO_N2\n"));
            QVERIFY(win1.documentController()->flushDrafts());
        }
        writeBytes(SessionManager::instancesDir() + '/' + deadInst + ".pid", "999992");

        // 2) Riapertura file + recupero (c2.sh): decodeLossy DEVE restare false e formato Win-1252+CRLF preservato!
        MainWindow win2;
        win2.resize(1000, 700);
        win2.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win2));
        bool load2Done = false;
        QObject::connect(win2.documentController(), &DocumentController::documentLoadCompleted, &win2,
                         [&](DocumentId) { load2Done = true; });
        win2.openFile(file, true, false);
        win2.recoverDraftsIfAny();
        QVERIFY(spinUntil([&] { return load2Done; }, 5000));

        QVERIFY2(!win2.activeTab()->decodeLossy,
                 "Il caricamento asincrono post-recupero ha marcato decodeLossy=true sulla bozza Windows-1252!");
        QVERIFY(!win2.editor()->isReadOnly());
        QCOMPARE(win2.activeTab()->encoding, TextEncoding::Windows1252);
        QCOMPARE(win2.activeTab()->eol, EolStyle::CRLF);
        QVERIFY2(win2.editor()->text().contains("LAVORO_MIO_N2"), "Il testo recuperato è andato perso!");

        // 3) Tentare "Riapri in ISO-8859-1" mentre modificato/recuperato DEVE chiedere conferma e NON scartare se negata!
        bool discardAsked = false;
        win2.setEncodingDiscardConfirmHookForTest([&] {
            discardAsked = true;
            return false;
        });
        QVERIFY(!win2.reopenTabWithEncoding(win2.activeTabIndex(), TextEncoding::Latin1));
        QVERIFY2(discardAsked, "reopenTabWithEncoding non ha chiesto conferma prima di scartare la bozza!");
        QVERIFY2(win2.editor()->text().contains("LAVORO_MIO_N2"),
                 "reopenTabWithEncoding ha distrutto il testo recuperato nonostante il rifiuto!");

        // 4) Salvataggio preserva byte 0xe8 (Windows-1252) e fine riga CRLF!
        QVERIFY(win2.saveTab(win2.activeTabIndex(), false));
        QCOMPARE(readBytes(file), QByteArray("msg = \"caff\xe8\"\r\nx = 1 # LAVORO_MIO_N2\r\n"));

        // 5) #8: Recupero SENZA argomenti (senza openFile prima) conserva anch'esso Windows-1252 e CRLF!
        const QString fileNoArgs = proj.path() + "/noargs.py";
        writeBytes(fileNoArgs, QByteArray("k = \"perch\xe9\"\r\n"));
        QString deadInst2;
        {
            MainWindow wA;
            deadInst2 = wA.instanceId();
            wA.openFile(fileNoArgs, true, false);
            QVERIFY(spinUntil([&] { return wA.activeTab() && wA.activeTab()->loadState == LoadState::Ready; }, 5000));
            QVERIFY(wA.reopenTabWithEncoding(wA.activeTabIndex(), TextEncoding::Windows1252));
            wA.editor()->setText(QString::fromUtf8("k = \"perché\"\n# NOARGS_OK\n"));
            QVERIFY(wA.documentController()->flushDrafts());
        }
        writeBytes(SessionManager::instancesDir() + '/' + deadInst2 + ".pid", "999993");

        MainWindow win3;
        win3.resize(1000, 700);
        win3.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win3));
        bool load3Done = false;
        QObject::connect(win3.documentController(), &DocumentController::documentLoadCompleted, &win3,
                         [&](DocumentId) { load3Done = true; });
        win3.recoverDraftsIfAny();
        QVERIFY(spinUntil([&] { return load3Done; }, 5000));
        QCOMPARE(win3.activeTab()->encoding, TextEncoding::Windows1252);
        QCOMPARE(win3.activeTab()->eol, EolStyle::CRLF);
        QVERIFY(win3.saveTab(win3.activeTabIndex(), false));
        QCOMPARE(readBytes(fileNoArgs), QByteArray("k = \"perch\xe9\"\r\n# NOARGS_OK\r\n"));
        SessionManager::clearAllDrafts();
    }

    // N7: Fallimento di autosalvataggio bozza deve segnalare errore all'utente e ritentare automaticamente
    // senza nuove battute finché la scrittura non riesce!
    void new7_draftAutosaveFailureReportedAndRetried()
    {
        if (::geteuid() == 0)
            QSKIP("Richiede permessi di file reali: l'amministratore legge e scrive anche i file protetti.");
        SessionManager::clearAllDrafts();
        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.documentController()->setDraftAutosaveIntervalsForTest(40, 120, 150);

        const QString instDir = SessionManager::recoveryDir() + '/' + win.instanceId();
        QDir().mkpath(instDir);
        QCOMPARE(::chmod(instDir.toLocal8Bit().constData(), 0500), 0);

        bool sawFail = false;
        bool sawRecovered = false;
        QObject::connect(win.documentController(), &DocumentController::draftPersistenceFailed, &win,
                         [&](DocumentId, const QString &) { sawFail = true; });
        QObject::connect(win.documentController(), &DocumentController::draftPersistenceRecovered, &win,
                         [&](DocumentId) { sawRecovered = true; });

        win.editor()->setText("testo con autosalvataggio bloccato N7\n");
        QVERIFY2(spinUntil([&] { return sawFail && win.activeTab()->draftPersistFailed; }, 3000),
                 "Il fallimento dell'autosalvataggio bozza è stato ignorato silenziosamente!");

        // Ripristina i permessi SENZA digitare alcun tasto: il timer di retry deve persistere automaticamente!
        QCOMPARE(::chmod(instDir.toLocal8Bit().constData(), 0700), 0);
        QVERIFY2(spinUntil([&] { return sawRecovered && !win.activeTab()->draftPersistFailed; }, 3000),
                 "Il retry automatico dell'autosalvataggio bozza non ha recuperato dopo il ripristino permessi!");

        writeBytes(SessionManager::instancesDir() + '/' + win.instanceId() + ".pid", "999994");
        const auto drafts = SessionManager::loadRecoverableDrafts(QStringLiteral("verifier-n7"));
        bool found = false;
        for (const auto &d : drafts)
            if (d.content.contains("autosalvataggio bloccato N7"))
                found = true;
        SessionManager::clearAllDrafts();
        QVERIFY2(found, "Dopo il retry riuscito la bozza non risulta leggibile su disco!");
    }

    // N9: Rinominare un file mentre la sua scheda è ancora in LoadState::Loading deve riavviare la lettura
    // sul nuovo percorso invece di lasciare la scheda bloccata in sola lettura!
    void new9_renameWhileLoadingRestartsRead()
    {
        QTemporaryDir proj;
        const QString oldFile = proj.path() + "/prima_n9.py";
        const QString newFile = proj.path() + "/dopo_n9.py";
        writeBytes(oldFile, "valore = 'contenuto_n9'\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        bool loadDone = false;
        QObject::connect(win.documentController(), &DocumentController::documentLoadCompleted, &win,
                         [&](DocumentId) { loadDone = true; });

        win.openFile(oldFile, true, false);
        QCOMPARE(win.activeTab()->loadState, LoadState::Loading);
        QVERIFY(win.editor()->isReadOnly());

        // Rinomina IMMEDIATAMENTE mentre è ancora in stato Loading!
        QVERIFY(QFile::rename(oldFile, newFile));
        QVERIFY(win.documentController()->onPathRenamed(oldFile, newFile));

        QVERIFY2(spinUntil([&] { return loadDone && win.activeTab()->loadState == LoadState::Ready; }, 5000),
                 "La scheda rinominata durante Loading è rimasta bloccata invece di completare la lettura!");
        QVERIFY(!win.editor()->isReadOnly());
        QCOMPARE(win.activeTab()->filePath, QFileInfo(newFile).canonicalFilePath());
        QVERIFY(win.editor()->text().contains("contenuto_n9"));
    }

    // #10: Due istanze che adottano la stessa bozza orfana ricevono draftId locali distinti e freschi,
    // preservando originInstanceId/originDraftId senza collisioni successive!
    void draft10_doubleAdoptionGetsFreshLocalIds()
    {
        SessionManager::clearAllDrafts();
        RecoveredDraft orig;
        orig.instanceId = QStringLiteral("inst-99999996-orig10");
        orig.draftId = QStringLiteral("shared-origin-id");
        orig.filePath = QStringLiteral("/tmp/shared10.py");
        orig.languageId = QStringLiteral("python");
        orig.content = "base_10\n";
        QVERIFY(SessionManager::saveDraft(orig));

        QString localA, localB;
        QVERIFY(SessionManager::adoptDraft(orig, QStringLiteral("inst-99999997-A"), &localA));
        // Simula una seconda istanza che aveva già letto `orig` prima della rimozione
        QVERIFY(SessionManager::saveDraft(orig));
        QVERIFY(SessionManager::adoptDraft(orig, QStringLiteral("inst-99999998-B"), &localB));

        QVERIFY(!localA.isEmpty() && !localB.isEmpty());
        QVERIFY2(localA != orig.draftId && localB != orig.draftId,
                 "adoptDraft ha riutilizzato il vecchio draftId invece di allocarne uno nuovo!");
        QVERIFY2(localA != localB, "Due adozioni hanno prodotto lo stesso draftId locale!");

        const auto all = SessionManager::loadRecoverableDrafts(QStringLiteral("inst-99999999-C"));
        int matchedOrigin = 0;
        for (const auto &r : all) {
            if (r.originInstanceId == orig.instanceId && r.originDraftId == orig.draftId)
                ++matchedOrigin;
        }
        SessionManager::clearAllDrafts();
        QCOMPARE(matchedOrigin, 2);
    }

    // #11: Se il file esiste sul disco ma non è rileggibile (chmod 200), save() NON deve mai scavalcare
    // il controllo e sovrascrivere con QSaveFile: deve fallire con needsSaveAs=true!
    void doc11_unreadableExistingFileBlocksOverwriteOffersSaveAs()
    {
        if (::geteuid() == 0)
            QSKIP("Richiede permessi di file reali: l'amministratore legge e scrive anche i file protetti.");
        QTemporaryDir proj;
        const QString file = proj.path() + "/protetto.py";
        writeBytes(file, "contenuto_originale_11\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFile(file, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));

        win.editor()->setText("tentativo_sovrascrittura\n");
        QCOMPARE(::chmod(file.toLocal8Bit().constData(), 0200), 0);

        const auto res = win.saveTabDirect(win.activeTabIndex());
        ::chmod(file.toLocal8Bit().constData(), 0600);

        QVERIFY(!res.ok);
        QVERIFY2(res.needsSaveAs, "save() su file esistente non rileggibile deve fallire con needsSaveAs=true!");
        QCOMPARE(readBytes(file), QByteArray("contenuto_originale_11\n"));
    }

    // #13: Dopo un autosalvataggio reale (generazione 1 su disco), se saveDraft fallisce durante la rinomina
    // di un file sporco, registra mappa fallback con la generazione REALE dei metadati così il recupero
    // da disco (loadRecoverableDrafts) apre il file col NUOVO percorso `newCanon`, non `oldCanon`!
    void draft13_renameWithUnwritableStateRecordsFallbackAndError()
    {
        if (::geteuid() == 0)
            QSKIP("Richiede permessi di file reali: l'amministratore legge e scrive anche i file protetti.");
        SessionManager::clearAllDrafts();
        QTemporaryDir proj;
        const QString oldFile = proj.path() + "/sporco_a.py";
        const QString newFile = proj.path() + "/sporco_b.py";
        writeBytes(oldFile, "x = 1\n");

        QString instId;
        QString draftId;
        quint64 savedGen = 0;
        QString oldCanon;
        QString newCanon;
        {
            MainWindow win;
            win.resize(1000, 700);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.openFile(oldFile, true, false);
            QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
            win.editor()->insert(QStringLiteral("# sporco_13\n"));
            // Persiste la bozza reale (generazione 1 su disco) PRIMA del chmod 0500!
            QVERIFY(win.documentController()->flushDrafts());
            savedGen = win.activeTab()->lastPersistedDraftGen;
            QVERIFY2(savedGen >= 1, "La bozza persistita deve registrare la generazione >= 1!");

            instId = win.instanceId();
            draftId = win.activeTab()->draftId;
            oldCanon = QFileInfo(oldFile).canonicalFilePath();
            const QString instDir = SessionManager::recoveryDir() + '/' + instId;
            QCOMPARE(::chmod(instDir.toLocal8Bit().constData(), 0500), 0);

            QVERIFY(QFile::rename(oldFile, newFile));
            newCanon = QFileInfo(newFile).canonicalFilePath();
            QVERIFY(win.documentController()->onPathRenamed(oldFile, newFile));

            ::chmod(instDir.toLocal8Bit().constData(), 0700);
            QVERIFY2(win.activeTab()->draftPersistFailed,
                     "Il fallimento di saveDraft durante rename non è stato registrato su draftPersistFailed!");
            // Simula crash prima del retry: deregistra l'istanza senza rimuovere la bozza su disco!
            SessionManager::unregisterInstance(instId);
        }

        // Verifica REALE del lettore di produzione (loadRecoverableDrafts legge metaGen == 1 dal .meta.json!)
        const auto recovered = SessionManager::loadRecoverableDrafts(QStringLiteral("inst-next-boot-13"));
        bool foundWithNewPath = false;
        for (const auto &d : recovered) {
            if (d.draftId == draftId) {
                QCOMPARE(d.generation, savedGen);
                QCOMPARE(d.filePath, newCanon);
                foundWithNewPath = true;
            }
        }
        QVERIFY2(foundWithNewPath,
                 "#13: loadRecoverableDrafts non ha risolto la rinomina usando la generazione reale nei metadati!");
        // Un altro file/bozza ricreato come `oldCanon` NON deve ereditare il vecchio fallback (#13)!
        QVERIFY(SessionManager::resolveRenameFallback(instId, QStringLiteral("altro-draft-id"), savedGen, oldCanon)
                    .isEmpty());
        SessionManager::retireRenameFallback(instId, draftId, savedGen);
        SessionManager::clearAllDrafts();
    }

    // N3: Una scheda sporca trattenuta da progetto A dopo il passaggio a progetto attendibile B
    // NON deve MAI usare gli strumenti (.venv / comando personalizzato) né il server LSP di B!
    void new3_retainedTabIsolatedFromNewProjectToolsAndLsp()
    {
        QTemporaryDir projA, projB;
        const QString fileA = projA.path() + "/a.py";
        const QString fileB = projB.path() + "/b.py";
        writeBytes(fileA, "print('da_A')\n");
        writeBytes(fileB, "print('da_B')\n");

        const QString markerB = projB.path() + "/B_TOOL_USED_ON_A";
        const QString fakeVenvB = projB.path() + "/.venv/bin/python";
        writeBytes(fakeVenvB, QByteArray("#!/bin/sh\ntouch \"" + markerB.toUtf8() + "\"\necho B_VENV\n"));
        QCOMPARE(::chmod(fakeVenvB.toLocal8Bit().constData(), 0755), 0);

        const QString lspLogB = projB.path() + "/lsp_b_opened.log";
        const QString mockLspB = projB.path() + "/mock_lsp_b.py";
        writeBytes(mockLspB, QStringLiteral(
            "import sys, json\n"
            "log = open(%1, 'a', buffering=1)\n"
            "while True:\n"
            "    hdr = b''\n"
            "    while not hdr.endswith(b'\\r\\n\\r\\n'):\n"
            "        ch = sys.stdin.buffer.read(1)\n"
            "        if not ch: sys.exit(0)\n"
            "        hdr += ch\n"
            "    n = 0\n"
            "    for l in hdr.decode().splitlines():\n"
            "        if l.lower().startswith('content-length:'): n = int(l.split(':')[1].strip())\n"
            "    msg = json.loads(sys.stdin.buffer.read(n).decode())\n"
            "    m = msg.get('method', '')\n"
            "    if m == 'initialize':\n"
            "        body = json.dumps({'jsonrpc':'2.0','id':msg['id'],'result':{'capabilities':{}}}).encode()\n"
            "        sys.stdout.buffer.write(f'Content-Length: {len(body)}\\r\\n\\r\\n'.encode() + body); sys.stdout.buffer.flush()\n"
            "    elif m == 'textDocument/didOpen':\n"
            "        log.write(msg['params']['textDocument']['uri'] + '\\n')\n")
            .arg('"' + lspLogB + '"').toUtf8());

        MainWindow win;
        win.setAutoSaveBeforeRunForTest(true);
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        // 1) Apre A, modifica a.py senza salvare (così resta trattenuto al cambio progetto)
        win.openFolder(projA.path(), false);
        win.openFile(fileA, false, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        win.editor()->setText("print('da_A_mod')\n");

        // 2) Passa a B attendibile, avvia mock LSP di B e apre b.py
        win.openFolder(projB.path(), true);
        const QString canonB = ProjectContext::canonicalizeDir(projB.path());
        LspClient *clientB = win.lspManager()->startCustomClient(
            QStringLiteral("python"), canonB, QStringLiteral("python3"), {mockLspB});
        QVERIFY(clientB != nullptr);
        QVERIFY(spinUntil([&] { return clientB->isInitialized(); }, 4000));

        // 3) Torna sulla scheda trattenuta a.py (di A) e prova sia edit/LSP sia F5!
        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        int idxA = -1;
        for (int i = 0; i < win.tabCount(); ++i)
            if (win.tabAt(i) && win.tabAt(i)->filePath.endsWith(QLatin1String("/a.py")))
                idxA = i;
        QVERIFY(idxA >= 0);
        tabs->setCurrentIndex(idxA);
        QCoreApplication::processEvents();
        QTest::qWait(300);

        // Trigger F5 reale su a.py trattenuto
        QAction *runAct = nullptr;
        for (QAction *a : win.findChildren<QAction *>())
            if (a->shortcut() == QKeySequence(Qt::Key_F5)) { runAct = a; break; }
        QVERIFY(runAct != nullptr);
        runAct->trigger();
        QTest::qWait(500);

        QVERIFY2(!QFileInfo::exists(markerB),
                 "F5 sulla scheda trattenuta a.py ha eseguito gli strumenti (.venv) del progetto B!");
        const QByteArray lspLog = readBytes(lspLogB);
        QVERIFY2(!lspLog.contains("a.py"),
                 qPrintable("La scheda trattenuta a.py di A è stata inviata al server LSP di B! Log: " + lspLog));
    }

    // #23 (diagnostica UI): protocolError di LspClient deve propagarsi alla GUI (status bar / banner avviso)!
    void lsp23_protocolErrorShownInGui()
    {
        QTemporaryDir dir;
        const QString badServer = dir.path() + "/bad_lsp_gui.py";
        writeBytes(badServer,
                   "import sys\n"
                   "sys.stdout.buffer.write(b'X-Bad-Header: ' + b'A'*25000)\n"
                   "sys.stdout.buffer.flush()\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        LspClient *c = win.lspManager()->startCustomClient(
            QStringLiteral("python"), dir.path(), QStringLiteral("python3"), {badServer});
        QVERIFY(c != nullptr);

        const bool sawUiMsg = spinUntil([&] {
            if (win.statusBar()->currentMessage().contains(QLatin1String("LSP")))
                return true;
            for (QLabel *l : win.findChildren<QLabel *>())
                if (l->isVisible() && l->text().contains(QLatin1String("LSP")))
                    return true;
            return false;
        }, 4000);
        QVERIFY2(sawUiMsg, "protocolError di LspClient non è stato mostrato all'utente nell'interfaccia!");
    }

    // #16: Cartelle con spazio finale ("repo ") non devono mai collidere con la cartella sorella ("repo")!
    void git16_trailingSpaceDirPreserved()
    {
        QTemporaryDir base;
        const QString repoNoSpace = base.path() + "/repo";
        const QString repoWithSpace = base.path() + "/repo ";
        QDir().mkpath(repoNoSpace);
        QDir().mkpath(repoWithSpace);

        auto initR = [](const QString &dir, const QString &content) {
            auto run = [&](const QStringList &args) {
                QProcess p;
                p.setWorkingDirectory(dir);
                p.start(QStringLiteral("git"), args);
                QVERIFY(p.waitForFinished(10000));
                QCOMPARE(p.exitCode(), 0);
            };
            run({"init", "-q", "-b", "main"});
            run({"config", "user.name", "Test"});
            run({"config", "user.email", "t@example.com"});
            writeBytes(dir + "/a.c", content.toUtf8());
            run({"add", "a.c"});
            run({"commit", "-q", "-m", "init"});
            writeBytes(dir + "/a.c", (content + "mod\n").toUtf8());
        };
        initR(repoNoSpace, "senza_spazio\n");
        initR(repoWithSpace, "con_spazio\n");

        GitClient gc;
        gc.setContext(1, repoWithSpace, true);
        QVERIFY(spinUntil([&] { return gc.lastStatus().isRepo; }, 5000));
        QCOMPARE(gc.workTreeRoot(), QDir(repoWithSpace).canonicalPath());
        gc.stageFile(QStringLiteral("a.c"));
        QVERIFY(spinUntil([&] { return gc.lastStatus().stagedFiles().contains(QStringLiteral("a.c")); }, 5000));

        QProcess st;
        st.setWorkingDirectory(repoNoSpace);
        st.start(QStringLiteral("git"), {"status", "--short"});
        QVERIFY(st.waitForFinished(5000));
        const QString outNoSpace = QString::fromUtf8(st.readAllStandardOutput());
        QVERIFY2(outNoSpace.startsWith(QLatin1String(" M a.c")),
                 qPrintable("repo senza spazio è stato modificato aprendo 'repo '! status: " + outNoSpace));
    }

    // N4: Al cambio di repository A -> B, la lista file viene svuotata subito così una riga vecchia di A
    // non può mai preparare un file omonimo in B!
    void new4_staleGitRowCannotStageNewRepo()
    {
        auto initR = [](const QString &dir) {
            auto run = [&](const QStringList &args) {
                QProcess p;
                p.setWorkingDirectory(dir);
                p.start(QStringLiteral("git"), args);
                QVERIFY(p.waitForFinished(10000));
                QCOMPARE(p.exitCode(), 0);
            };
            run({"init", "-q", "-b", "main"});
            run({"config", "user.name", "Test"});
            run({"config", "user.email", "t@example.com"});
            writeBytes(dir + "/same.c", "v1\n");
            run({"add", "same.c"});
            run({"commit", "-q", "-m", "init"});
            writeBytes(dir + "/same.c", "v2\n");
        };
        QTemporaryDir repoA, repoB;
        initR(repoA.path());
        initR(repoB.path());

        GitPanel panel;
        panel.setProjectContext(1, repoA.path(), true);
        QVERIFY(spinUntil([&] { return panel.fileList()->count() == 1; }, 5000));

        panel.setProjectContext(2, repoB.path(), true);
        QCOMPARE(panel.fileList()->count(), 0);
        QVERIFY(!panel.fileList()->isEnabled());

        QVERIFY(spinUntil([&] { return panel.fileList()->isEnabled() && panel.fileList()->count() == 1; }, 5000));
        QVERIFY(panel.client()->lastStatus().stagedFiles().isEmpty());
    }

    // N10: Aprire un altro file nello stesso progetto già attendibile non deve annullare un commit Git pendente!
    void new10_openingFileInSameProjectDoesNotCancelCommit()
    {
        QTemporaryDir repo;
        auto run = [&](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(repo.path());
            p.start(QStringLiteral("git"), args);
            QVERIFY(p.waitForFinished(10000));
            QCOMPARE(p.exitCode(), 0);
        };
        run({"init", "-q", "-b", "main"});
        run({"config", "user.name", "Test"});
        run({"config", "user.email", "t@example.com"});
        writeBytes(repo.path() + "/a.c", "int a = 1;\n");
        writeBytes(repo.path() + "/b.c", "int b = 2;\n");
        run({"add", "-A"});
        run({"commit", "-q", "-m", "init"});
        writeBytes(repo.path() + "/a.c", "int a = 2;\n");
        run({"add", "a.c"});

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(repo.path(), true);
        QVERIFY(spinUntil([&] { return win.gitPanel()->client()->lastStatus().isRepo; }, 5000));

        win.gitPanel()->triggerCommit(QStringLiteral("COMMIT_N10_DEVE_RIUSCIRE"));
        win.openFile(repo.path() + "/b.c", true, false);

        const bool committed = spinUntil([&] {
            QProcess logP;
            logP.setWorkingDirectory(repo.path());
            logP.start(QStringLiteral("git"), {"log", "-1", "--format=%s"});
            logP.waitForFinished(3000);
            return QString::fromUtf8(logP.readAllStandardOutput()).trimmed() == QLatin1String("COMMIT_N10_DEVE_RIUSCIRE");
        }, 6000);
        QVERIFY2(committed, "Aprire un file nello stesso progetto ha annullato il commit Git pendente!");
    }

    // Aggiornamento riquadro differenze dopo spunta nel pannello Git!
    void gitDiffRefreshesAutomaticallyAfterCheckboxToggle()
    {
        QTemporaryDir repo;
        auto run = [&](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(repo.path());
            p.start(QStringLiteral("git"), args);
            QVERIFY(p.waitForFinished(10000));
            QCOMPARE(p.exitCode(), 0);
        };
        run({"init", "-q", "-b", "main"});
        run({"config", "user.name", "Test"});
        run({"config", "user.email", "t@example.com"});
        writeBytes(repo.path() + "/x.c", "int x = 1;\n");
        run({"add", "x.c"});
        run({"commit", "-q", "-m", "init"});
        writeBytes(repo.path() + "/x.c", "int x = 42;\n");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(repo.path(), true);
        win.showSidebarView(MainWindow::SidebarView::Git);
        QVERIFY(spinUntil([&] { return win.gitPanel()->fileList()->count() == 1; }, 5000));

        QListWidgetItem *item = win.gitPanel()->fileList()->item(0);
        QVERIFY(item != nullptr);
        emit win.gitPanel()->fileList()->itemClicked(item);
        QVERIFY(spinUntil([&] { return win.gitDiffView()->toPlainText().contains(QLatin1String("da preparare")); }, 4000));

        item->setCheckState(Qt::Checked);
        QVERIFY2(spinUntil([&] {
                     const QString t = win.gitDiffView()->toPlainText();
                     return t.contains(QLatin1String("preparate (nell'indice)")) &&
                            !t.contains(QLatin1String("ancora da preparare"));
                 }, 5000),
                 qPrintable("Dopo la spunta il riquadro differenze è rimasto obsoleto:\n" + win.gitDiffView()->toPlainText()));

        QListWidgetItem *item2 = win.gitPanel()->fileList()->item(0);
        QVERIFY(item2 != nullptr);
        item2->setCheckState(Qt::Unchecked);
        QVERIFY2(spinUntil([&] {
                     return win.gitDiffView()->toPlainText().contains(QLatin1String("ancora da preparare"));
                 }, 5000),
                 qPrintable("Dopo la rimozione della spunta il diff non si è aggiornato:\n" + win.gitDiffView()->toPlainText()));
    }

    // #19: (a) Due capitoli nello stesso main (capA rev alta -> capB rev bassa): la modifica su capB
    // NON viene scartata; (b) cambiando main verso un file rotto, il PDF vecchio di A viene invalidato!
    void latex19_multiChapterMonotonicRevAndStalePdfCleared()
    {
        QTemporaryDir proj;
        const QString mainTex = proj.path() + "/tesi.tex";
        const QString capA = proj.path() + "/capA.tex";
        const QString capB = proj.path() + "/capB.tex";
        const QString rotto = proj.path() + "/rotto.tex";
        writeBytes(mainTex, "\\documentclass{article}\n\\begin{document}\n\\input{capA}\n\\input{capB}\n\\end{document}\n");
        writeBytes(capA, "Capitolo A iniziale.\n");
        writeBytes(capB, "Capitolo B iniziale.\n");
        writeBytes(rotto, "\\documentclass{article}\n\\begin{document}\n\\undefinedcmdxyz{1\n\\end{document}\n");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);

        // 1) Apre capA e fa 10 modifiche così la sua revisione supera ampiamente quella di capB
        win.openFile(capA, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        for (int i = 0; i < 10; ++i)
            QTest::keyClicks(win.editor(), "x");
        QVERIFY(win.editor()->revision() >= 10);
        QVERIFY(spinUntil([&] {
            return win.pdfView()->hasDocument() && win.pdfView()->displayedRevision() >= 10 &&
                   win.preview()->state() == PreviewController::State::Idle;
        }, 15000));
        const quint64 revAfterA = win.pdfView()->displayedRevision();
        QVERIFY(revAfterA >= 10);

        // 2) Passa a capB (stesso main tesi.tex, revisione editor bassa = 1) e digita UNA modifica!
        win.openFile(capB, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        QVERIFY(win.editor()->revision() < revAfterA);
        QTest::keyClicks(win.editor(), "CapitoloBMod19");
        QVERIFY2(spinUntil([&] {
                     return win.preview()->state() == PreviewController::State::Idle &&
                            win.pdfView()->displayedRevision() > revAfterA && win.lastResult().ok;
                 }, 15000),
                 "La modifica su capB (revisione editor più bassa di capA sullo stesso main) è stata scartata!");

        // 3) Cambia documento principale verso rotto.tex (che fallisce subito): il PDF di tesi.tex DEVE sparire!
        win.openFile(rotto, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        QVERIFY(spinUntil([&] {
            return win.preview()->mainRelPath() == QLatin1String("rotto.tex") &&
                   win.preview()->state() == PreviewController::State::Idle && !win.lastResult().ok;
        }, 15000));
        QVERIFY2(!win.pdfView()->hasDocument(),
                 "Cambiando verso un documento LaTeX rotto è rimasto visibile il vecchio PDF del documento precedente!");
        QVERIFY2(!win.statusText().contains(QLatin1String("Ultima versione valida")),
                 qPrintable("Stato errato su documento rotto: " + win.statusText()));
    }

    // N5: Un'esportazione PDF chiesta su A NON deve mai essere soddisfatta dalla compilazione F5 di B!
    void new5_exportCancelledOnTargetSwitch()
    {
        QTemporaryDir proj;
        const QString fA = proj.path() + "/a.tex";
        const QString fB = proj.path() + "/b.tex";
        const QString outA = proj.path() + "/export_A.pdf";
        writeBytes(fA, "\\documentclass{article}\n\\begin{document}\nDoc A\n\\end{document}\n");
        writeBytes(fB, "\\documentclass{article}\n\\begin{document}\nDoc B\n\\end{document}\n");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);

        win.openFile(fA, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        win.setSimulatedDelay(1500);
        win.setExportPathForTest(outA);
        win.exportPdf();

        // Prima che A consegni, passa subito a B, toglie il ritardo e lancia F5 (Full) su B!
        win.openFile(fB, true, false);
        QVERIFY(spinUntil([&] { return win.fileLoaded(); }, 3000));
        win.setSimulatedDelay(0);
        win.preview()->requestFull();
        QVERIFY(spinUntil([&] {
            return win.preview()->mainRelPath() == QLatin1String("b.tex") &&
                   win.lastResult().kind == CompileResult::Full && win.lastResult().ok &&
                   win.preview()->state() == PreviewController::State::Idle;
        }, 20000));

        QVERIFY2(!QFileInfo::exists(outA),
                 "L'esportazione PDF richiesta per A è stata soddisfatta erroneamente dalla compilazione F5 di B!");
    }

    // N8 (d2.sh / c3.sh): Foglio LaTeX senza progetto (scratch) compila realmente con F5 producendo il PDF!
    void new8_scratchLatexWithoutProjectCompilesWithF5()
    {
        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        // 1) Scrive sorgente LaTeX nel foglio vuoto senza progetto: viene proposto "latex"
        win.editor()->setText("\\documentclass{article}\n\\begin{document}\nProva scratch N8\n\\end{document}\n");
        QCOMPARE(win.activeTab()->proposedLanguageId, QStringLiteral("latex"));

        // 2) Accetta LaTeX (come clic su "Usa LaTeX" in d2.sh o Ctrl+L in c3.sh)
        win.setActiveTabLanguage(QStringLiteral("latex"));
        QVERIFY(win.preview()->isEnabled());
        QVERIFY(!win.statusText().contains(QLatin1String("disattivata")));

        // 3) Preme F5 reale: deve produrre un PDF valido (Full)
        QAction *runAct = nullptr;
        for (QAction *a : win.findChildren<QAction *>())
            if (a->shortcut() == QKeySequence(Qt::Key_F5)) { runAct = a; break; }
        QVERIFY(runAct != nullptr);
        runAct->trigger();

        QVERIFY2(spinUntil([&] {
                     return win.lastResult().ok && win.lastResult().kind == CompileResult::Full &&
                            win.pdfView()->hasDocument() && QFileInfo::exists(win.lastResult().pdfPath);
                 }, 20000),
                 qPrintable("F5 su foglio LaTeX senza progetto non ha prodotto il PDF! Stato: " + win.statusText() +
                            " errore: " + win.lastResult().failure));
        QVERIFY(readBytes(win.lastResult().pdfPath).startsWith("%PDF-"));
    }

    // N14: Espandere una cartella, lasciarla aggiornare, richiuderla e fare un altro refresh:
    // la cartella richiusa dall'utente DEVE restare chiusa!
    void new14_collapsedFolderStaysCollapsedAcrossRefreshes()
    {
        QTemporaryDir proj;
        QDir().mkpath(proj.path() + "/moduli");
        writeBytes(proj.path() + "/moduli/a.c", "int a;\n");
        writeBytes(proj.path() + "/moduli/b.c", "int b;\n");
        writeBytes(proj.path() + "/root.c", "int r;\n");

        FileExplorer explorer;
        explorer.resize(300, 500);
        explorer.show();
        QVERIFY(QTest::qWaitForWindowExposed(&explorer));
        bool done = false;
        QObject::connect(&explorer, &FileExplorer::refreshFinished, &explorer, [&] { done = true; });
        explorer.setRootPath(proj.path());
        QVERIFY(spinUntil([&] { return done && explorer.tree()->topLevelItemCount() >= 2; }, 5000));

        auto findModuli = [&]() -> QTreeWidgetItem * {
            for (int i = 0; i < explorer.tree()->topLevelItemCount(); ++i)
                if (explorer.tree()->topLevelItem(i)->text(0) == QLatin1String("moduli"))
                    return explorer.tree()->topLevelItem(i);
            return nullptr;
        };

        // 1) Espande "moduli" e provoca un refresh: deve restare espansa
        QTreeWidgetItem *mod = findModuli();
        QVERIFY(mod != nullptr);
        mod->setExpanded(true);
        QVERIFY(spinUntil([&] { return mod->childCount() == 2; }, 3000));

        done = false;
        explorer.refresh();
        QVERIFY(spinUntil([&] { return done; }, 5000));
        mod = findModuli();
        QVERIFY(mod != nullptr);
        QVERIFY2(mod->isExpanded(), "La cartella espansa non è stata conservata dopo il primo refresh!");

        // 2) L'utente richiude "moduli" e provoca un nuovo refresh: DEVE restare chiusa (N14)!
        mod->setExpanded(false);
        QCoreApplication::processEvents();
        done = false;
        explorer.refresh();
        QVERIFY(spinUntil([&] { return done; }, 5000));
        mod = findModuli();
        QVERIFY(mod != nullptr);
        QVERIFY2(!mod->isExpanded(), "FileExplorer ha riaperto la cartella 'moduli' che l'utente aveva richiuso (N14)!");
    }

    // E4 CRITICO (Mutazione #1): Il recupero NON deve MAI sovrascrivere un buffer già modificato in editor!
    void e4_recoveryNeverOverwritesModifiedBuffer()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir proj;
        const QString file = proj.path() + QStringLiteral("/lavoro.py");
        writeBytes(file, "v0 = 0\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        win.openFile(file, true, false);
        QVERIFY(spinUntil([&] { return win.editor() && win.fileLoaded(); }, 4000));

        // L'utente modifica il buffer (hasRecoveredDraft == false, isModified == true)
        const QString liveUserEdit = QStringLiteral("v_utente_vivo = 999\n");
        win.editor()->setText(liveUserEdit);
        win.editor()->setModified(true);
        QVERIFY(win.editor()->isModified());
        QVERIFY(!win.activeTab()->hasRecoveredDraft);
        const QString originalDraftId = win.activeTab()->draftId;

        // Diventa disponibile una bozza orfana dello stesso percorso (es. altra istanza terminata)
        RecoveredDraft orphan;
        orphan.instanceId = QStringLiteral("inst-99999991-dead");
        orphan.draftId = QStringLiteral("draft-orphan-crit");
        orphan.projectDir = QFileInfo(proj.path()).canonicalFilePath();
        orphan.filePath = QFileInfo(file).canonicalFilePath();
        orphan.languageId = QStringLiteral("python");
        orphan.content = "v_bozza_orfana = 111\n";
        QVERIFY(SessionManager::saveDraft(orphan));

        // Attiva il recupero (es. riapertura cartella / recoverDraftsIfAny)
        win.recoverDraftsIfAny(proj.path());
        QCoreApplication::processEvents();

        // Entrambi i contenuti DEVONO sopravvivere in schede distinte: il buffer dell'utente NON deve essere sovrascritto!
        bool foundUserLive = false;
        bool foundOrphan = false;
        for (int i = 0; i < win.tabCount(); ++i) {
            DocumentRecord *r = win.tabAt(i);
            if (!r || !r->editor)
                continue;
            if (r->editor->text() == liveUserEdit && r->draftId == originalDraftId)
                foundUserLive = true;
            if (r->editor->text() == QStringLiteral("v_bozza_orfana = 111\n") && r->draftId != originalDraftId)
                foundOrphan = true;
        }
        SessionManager::clearAllDrafts();
        QVERIFY2(foundUserLive, "CRITICO: il recupero ha sovrascritto il buffer modificato dell'utente!");
        QVERIFY2(foundOrphan, "La bozza orfana deve essere aperta come copia di recupero separata!");
    }

    // E4 (#10): Due istanze adottano la stessa bozza orfana e la modificano diversamente:
    // al recupero successivo la GUI DEVE aprire ENTRAMBE le versioni divergenti (nessuna nascosta)!
    void e4_doubleAdoptionDivergedEditsOpenBothTabs()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir proj;
        const QString file = proj.path() + QStringLiteral("/condiviso.py");
        writeBytes(file, "base = 0\n");

        RecoveredDraft orig;
        orig.instanceId = QStringLiteral("inst-99999990-orig");
        orig.draftId = QStringLiteral("draft-root-10");
        orig.projectDir = QFileInfo(proj.path()).canonicalFilePath();
        orig.filePath = QFileInfo(file).canonicalFilePath();
        orig.languageId = QStringLiteral("python");
        orig.content = "base_bozza\n";
        QVERIFY(SessionManager::saveDraft(orig));

        // Istanza A adotta e modifica in VERSIONE_A
        QString localA;
        QVERIFY(SessionManager::adoptDraft(orig, QStringLiteral("inst-99999992-A"), &localA));
        RecoveredDraft modA = orig;
        modA.instanceId = QStringLiteral("inst-99999992-A");
        modA.draftId = localA;
        modA.originInstanceId = orig.instanceId;
        modA.originDraftId = orig.draftId;
        modA.content = "VERSIONE_DIVERGENTE_A = 1\n";
        QVERIFY(SessionManager::saveDraft(modA));

        // Istanza B adotta lo stesso antenato e modifica in VERSIONE_B
        QVERIFY(SessionManager::saveDraft(orig));
        QString localB;
        QVERIFY(SessionManager::adoptDraft(orig, QStringLiteral("inst-99999993-B"), &localB));
        RecoveredDraft modB = orig;
        modB.instanceId = QStringLiteral("inst-99999993-B");
        modB.draftId = localB;
        modB.originInstanceId = orig.instanceId;
        modB.originDraftId = orig.draftId;
        modB.content = "VERSIONE_DIVERGENTE_B = 2\n";
        QVERIFY(SessionManager::saveDraft(modB));

        // Terza finestra recupera il progetto: DEVONO comparire ENTRAMBE le schede!
        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        QCoreApplication::processEvents();

        bool foundA = false, foundB = false;
        for (int i = 0; i < win.tabCount(); ++i) {
            if (DocumentRecord *r = win.tabAt(i); r && r->editor) {
                if (r->editor->text() == QStringLiteral("VERSIONE_DIVERGENTE_A = 1\n"))
                    foundA = true;
                if (r->editor->text() == QStringLiteral("VERSIONE_DIVERGENTE_B = 2\n"))
                    foundB = true;
            }
        }
        SessionManager::clearAllDrafts();
        QVERIFY2(foundA && foundB,
                 qPrintable(QStringLiteral("#10: una versione divergente è stata nascosta! foundA=%1 foundB=%2")
                                .arg(foundA)
                                .arg(foundB)));
    }

    // E4 (#25): Sessione di B con scheda attiva 0 e scheda sporca di A rimasta davanti:
    // al ripristino di B la scheda attiva deve essere quella di B (non la scheda sporca di A)!
    void e4_sessionRestoreActiveTabWithRetainedDirtyTab()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir projA, projB;
        const QString fileA = projA.path() + QStringLiteral("/sporco_a.py");
        const QString fileB1 = projB.path() + QStringLiteral("/b1.py");
        const QString fileB2 = projB.path() + QStringLiteral("/b2.py");
        writeBytes(fileA, "a = 1\n");
        writeBytes(fileB1, "b1 = 1\n");
        writeBytes(fileB2, "b2 = 2\n");

        // Prima salva una sessione pulita per B con b1 e b2 (b1 attiva, indice 0 nella sessione di B)
        {
            MainWindow wb;
            wb.resize(1000, 700);
            wb.show();
            QVERIFY(QTest::qWaitForWindowExposed(&wb));
            wb.openFolder(projB.path(), true);
            wb.openFile(fileB1, true, false);
            wb.openFile(fileB2, true, false);
            QVERIFY(spinUntil([&] { return wb.fileLoaded(); }, 3000));
            // Rende attiva b1 (indice 0 nella sessione di B!)
            for (int i = 0; i < wb.tabCount(); ++i)
                if (wb.tabAt(i) && wb.tabAt(i)->filePath.endsWith(QStringLiteral("b1.py")))
                    wb.openFile(fileB1, true, false);
            wb.persistSession();
        }

        // Ora apre A, sporca fileA (resta scheda 0), poi passa a B: la scheda attiva DEVE essere b1.py, NON sporco_a.py!
        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(projA.path(), true);
        win.openFile(fileA, true, false);
        QVERIFY(spinUntil([&] { return win.editor() && win.fileLoaded(); }, 3000));
        win.editor()->setText("a = 999 # sporco\n");
        win.editor()->setModified(true);

        win.openFolder(projB.path(), true);
        QVERIFY(spinUntil([&] { return win.activeTab() != nullptr; }, 3000));
        QVERIFY2(win.activeTab()->filePath.endsWith(QStringLiteral("b1.py")),
                 qPrintable("#25: la sessione di B ha attivato la scheda sbagliata: " + win.activeTab()->filePath));
    }

    // E4: Base registrata dopo Salva = hash dei byte committati (se un altro autore scrive B prima della rilettura,
    // Lesto segnala subito conflitto esterno e NON adotta B come propria base pulita!).
    void e4_saveBaseHashDetectsConcurrentExternalWrite()
    {
        QTemporaryDir proj;
        const QString file = proj.path() + QStringLiteral("/race.txt");
        writeBytes(file, "v0\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFile(file, true, false);
        QVERIFY(spinUntil([&] { return win.editor() && win.fileLoaded(); }, 3000));

        win.editor()->setText(QStringLiteral("versione_A_lesto\n"));
        // Simula una scrittura concorrente di B nell'istante tra QSaveFile::commit() e la rilettura su disco
        bool hookFired = false;
        win.documentController()->setAfterSaveCommitHookForTest([&](const QString &savedPath) {
            if (!hookFired) {
                hookFired = true;
                writeBytes(savedPath, "versione_B_altro_autore\n");
            }
        });
        const auto res1 = win.saveTabDirect(win.activeTabIndex());
        win.documentController()->setAfterSaveCommitHookForTest({});
        QVERIFY(hookFired);
        QVERIFY(res1.ok);
        QVERIFY2(win.activeTab()->externalConflict,
                 "Una modifica concorrente avvenuta tra commit e rilettura deve segnalare subito conflitto esterno!");

        // Al salvataggio successivo Lesto DEVE chiedere conferma (non accettare B come base già nota!)
        win.editor()->setText(QStringLiteral("versione_A2_lesto\n"));
        const auto res2 = win.saveTabDirect(win.activeTabIndex());
        QVERIFY(!res2.ok);
        QVERIFY2(res2.needsConflictPrompt,
                 "La base registrata dopo Salva aveva adottato la versione di un altro autore invece dei byte committati!");
        QCOMPARE(readBytes(file), QByteArray("versione_B_altro_autore\n"));
    }

    // E4 (#8): Bozza legacy senza metadati di formato su file disco Windows-1252 (non UTF-8):
    // deve conservare "codifica sconosciuta" e bloccare il salvataggio in UTF-8 finché l'utente non sceglie la codifica!
    void e4_legacyDraftNonUtf8DiskRequiresEncodingChoice()
    {
        SessionManager::clearAllDrafts();
        QTemporaryDir proj;
        const QString file = proj.path() + QStringLiteral("/win1252.txt");
        // Byte Windows-1252 non UTF-8 valido ("perché\r\n" in CP1252: 0xE9)
        writeBytes(file, QByteArray("perch\xe9\r\n"));

        // Scrive manualmente una bozza legacy SENZA metadati encoding/eol
        const QString legacyDir = SessionManager::recoveryDir() + QStringLiteral("/inst-99999988-leg");
        QDir().mkpath(legacyDir);
        const QString draftId = QStringLiteral("legacy-win1252-8");
        const QByteArray content = "perch\xc3\xa9 modificato\n";
        writeBytes(legacyDir + '/' + draftId + QStringLiteral(".content"), content);
        QJsonObject meta;
        meta.insert(QStringLiteral("instanceId"), QStringLiteral("inst-99999988-leg"));
        meta.insert(QStringLiteral("draftId"), draftId);
        meta.insert(QStringLiteral("projectDir"), QFileInfo(proj.path()).canonicalFilePath());
        meta.insert(QStringLiteral("filePath"), QFileInfo(file).canonicalFilePath());
        meta.insert(QStringLiteral("languageId"), QStringLiteral("text"));
        meta.insert(QStringLiteral("size"), qint64(content.size()));
        meta.insert(QStringLiteral("sha256"),
                    QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex()));
        writeBytes(legacyDir + '/' + draftId + QStringLiteral(".meta.json"),
                   QJsonDocument(meta).toJson(QJsonDocument::Compact));

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        QVERIFY(spinUntil([&] {
            return win.activeTab() && win.activeTab()->hasRecoveredDraft && win.activeTab()->diskVersion.valid();
        }, 4000));

        QCOMPARE(win.editor()->text(), QString::fromUtf8(content));
        QVERIFY2(!win.activeTab()->hasFormatMeta,
                 "#8: una bozza legacy su disco Windows-1252 non deve dichiarare il formato noto come UTF-8!");

        // Tentativo di salvataggio prima della scelta esplicita di codifica -> bloccato con needsEncodingChoice!
        const auto resBlocked = win.saveTabDirect(win.activeTabIndex(), {}, win.activeTab()->diskVersion);
        QVERIFY(!resBlocked.ok);
        QVERIFY2(resBlocked.needsEncodingChoice,
                 "#8: save() ha rischiato di riscrivere un file Windows-1252 in UTF-8 senza scelta esplicita!");

        // Scelta esplicita Windows-1252 (conservando il testo recuperato!) -> salvataggio riuscito in CP1252!
        QVERIFY(win.documentController()->setBufferEncoding(win.activeTab()->id, TextEncoding::Windows1252, false));
        const auto resOk = win.saveTabDirect(win.activeTabIndex(), {}, win.activeTab()->diskVersion);
        QVERIFY(resOk.ok);
        QCOMPARE(readBytes(file), QByteArray("perch\xe9 modificato\r\n"));
        SessionManager::clearAllDrafts();
    }

    // E5: File LaTeX con nome aperto senza fiducia non eredita l'eccezione scratch,
    //     e una scheda LaTeX sporca trattenuta da A non attendibile NON eredita la fiducia di B (N3)!
    void e5_namedLatexUntrustedNoAutoCompileAndRetainedTabN3()
    {
        QTemporaryDir dirSolo, projA, projB;
        const QString soloTex = dirSolo.path() + QStringLiteral("/solo.tex");
        const QString aTex = projA.path() + QStringLiteral("/a.tex");
        const QString bTex = projB.path() + QStringLiteral("/b.tex");
        writeBytes(soloTex, "\\documentclass{article}\\begin{document}Solo\\end{document}\n");
        writeBytes(aTex, "\\documentclass{article}\\begin{document}A\\end{document}\n");
        writeBytes(bTex, "\\documentclass{article}\\begin{document}B\\end{document}\n");

        // 1) File .tex con nome aperto da CLI senza progetto e senza --trust: NON deve compilare!
        {
            MainWindow win;
            win.resize(1000, 700);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.openFile(soloTex, false, false);
            QVERIFY(spinUntil([&] { return win.editor() && win.fileLoaded(); }, 3000));
            QTest::qWait(250);
            QVERIFY2(!win.preview()->isEnabled(),
                     "Un file .tex con nome aperto senza fiducia ha ereditato l'eccezione scratch!");
            QCOMPARE(win.preview()->startedJobs(), 0);
        }

        // 2) N3: scheda LaTeX sporca trattenuta da A non attendibile -> passaggio a B attendibile:
        //    riattivare la scheda di A NON deve abilitare preview o esportazione con la fiducia di B!
        {
            MainWindow win;
            win.resize(1000, 700);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.openFolder(projA.path(), false); // A NON attendibile
            win.openFile(aTex, false, false);
            QVERIFY(spinUntil([&] { return win.editor() && win.fileLoaded(); }, 3000));
            win.editor()->setText("\\documentclass{article}\\begin{document}A sporco\\end{document}\n");
            win.editor()->setModified(true);

            win.openFolder(projB.path(), true); // B attendibile
            QVERIFY(win.isProjectTrusted());
            // Torna sulla scheda trattenuta di A (non attendibile!)
            win.openFile(aTex, false, false);
            QTest::qWait(250);
            QVERIFY2(!win.preview()->isEnabled(),
                     "N3: la scheda LaTeX trattenuta di A non attendibile ha ereditato la fiducia di B!");
            const int jobsBefore = win.preview()->startedJobs();
            win.exportPdf();
            QTest::qWait(200);
            QCOMPARE(win.preview()->startedJobs(), jobsBefore);
        }
    }

    // E5 (N5): Avvia F5 (Full senza requestId), modifica il testo e chiedi Esporta PDF prima che F5 finisca:
    // l'esportazione NON deve essere soddisfatta dal primo Full obsoleto, ma solo dal proprio requestId!
    void e5_exportPdfRequestIdMatchesExactJobN5()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("pdflatex")).isEmpty() ||
            QStandardPaths::findExecutable(QStringLiteral("latexmk")).isEmpty())
            QSKIP("Richiede pdflatex e latexmk.");
        QTemporaryDir proj;
        const QString tex = proj.path() + QStringLiteral("/doc.tex");
        writeBytes(tex, "\\documentclass{article}\\begin{document}VERPRIMA\\end{document}\n");

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(proj.path(), true);
        win.openFile(tex, true, false);
        QVERIFY(spinUntil([&] { return win.editor() && win.fileLoaded(); }, 4000));
        QVERIFY(spinUntil([&] { return win.pdfView()->hasDocument(); }, 15000));

        const QString exportedPdf = proj.path() + QStringLiteral("/out_n5.pdf");
        win.setExportPathForTest(exportedPdf);
        win.setSimulatedDelay(350);

        // 1) Avvia F5 (requestId = 0) su VERPRIMA
        win.preview()->requestFull(0);
        QTest::qWait(80);
        // 2) Modifica in VERSECONDA mentre F5 è ancora in corso e chiede Esporta PDF!
        win.editor()->setText(QStringLiteral("\\documentclass{article}\\begin{document}VERSECONDA\\end{document}\n"));
        win.exportPdf();

        QVERIFY2(spinUntil([&] { return QFileInfo::exists(exportedPdf); }, 25000),
                 "L'esportazione PDF N5 non è stata completata!");
        // Verifica REALE leggendo il testo del PDF esportato su disco: DEVE contenere VERSECONDA e NON VERPRIMA!
        QVERIFY(win.lastResult().requestId != 0);
        QVERIFY(win.lastResult().ok);
        QPdfDocument pdfDoc;
        QCOMPARE(pdfDoc.load(exportedPdf), QPdfDocument::Error::None);
        QVERIFY(pdfDoc.pageCount() >= 1);
        const QString pdfText = pdfDoc.getAllText(0).text();
        QVERIFY2(pdfText.contains(QStringLiteral("VERSECONDA")),
                 qPrintable(QStringLiteral("Il PDF esportato non contiene VERSECONDA! Testo letto: ") + pdfText));
        QVERIFY2(!pdfText.contains(QStringLiteral("VERPRIMA")),
                 qPrintable(QStringLiteral("Il PDF esportato contiene ancora VERPRIMA! Testo letto: ") + pdfText));
    }

    // E5 (#20): Salva con nome di un capitolo LaTeX in un altro progetto E primo salvataggio di un foglio
    // senza nome nel progetto devono entrambi riconfigurare subito il target LaTeX attivo!
    void e5_saveAsLatexReconfiguresTarget20()
    {
        QTemporaryDir projA, projB;
        const QString capA = projA.path() + QStringLiteral("/cap1.tex");
        const QString mainA = projA.path() + QStringLiteral("/mainA.tex");
        const QString mainB = projB.path() + QStringLiteral("/mainB.tex");
        const QString capB = projB.path() + QStringLiteral("/cap1.tex");
        writeBytes(capA, "Capitolo uno.\n");
        writeBytes(mainA, "\\documentclass{article}\\begin{document}\\input{cap1}\\end{document}\n");
        writeBytes(mainB, "\\documentclass{article}\\begin{document}\\input{cap1}\\end{document}\n");
        ProjectContext::persistDirTrust(projB.path(), true);

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFolder(projA.path(), true);
        win.openFile(capA, true, false);
        QVERIFY(spinUntil([&] { return win.editor() && win.fileLoaded(); }, 4000));
        QCOMPARE(win.currentLatexMainRelPath(), QStringLiteral("mainA.tex"));

        // 1) Salva con nome in projB/cap1.tex -> il target deve aggiornarsi a mainB.tex in projB!
        const auto res = win.saveTabDirect(win.activeTabIndex(), capB, std::nullopt, true);
        QVERIFY(res.ok);
        QCOMPARE(win.currentLatexMainRelPath(), QStringLiteral("mainB.tex"));
        QCOMPARE(QFileInfo(win.preview()->projectDir()).canonicalFilePath(),
                 QFileInfo(projB.path()).canonicalFilePath());

        // 2) Primo salvataggio di un foglio LaTeX SENZA NOME dentro projA -> esce subito dallo scratch!
        win.newUntitledTab(QStringLiteral("latex"));
        win.editor()->insert(QStringLiteral("\\documentclass{article}\\begin{document}NUOVO_20\\end{document}\n"));
        const QString firstSaved = projA.path() + QStringLiteral("/primo_salvataggio.tex");
        const auto resFirst = win.saveTabDirect(win.activeTabIndex(), firstSaved, std::nullopt, true);
        QVERIFY(resFirst.ok);
        QCOMPARE(QFileInfo(win.preview()->projectDir()).canonicalFilePath(),
                 QFileInfo(projA.path()).canonicalFilePath());
        QVERIFY2(win.activeTab()->ownerProjectId == win.projectContext()->id(),
                 "#20: il foglio senza nome salvato dentro projA deve appartenere a projA!");
    }

    // E6 (#15): Anche se .git/config cambia pushurl fra la conferma e l'avvio di git push,
    // pushResolved() spinge ESCLUSIVAMENTE alle URL confermate (zero TOCTOU sul nome del remoto!).
    void e6_git15_pushToConfirmedUrlsImmuneToConfigRebind()
    {
        QTemporaryDir base;
        const QString bareOk = base.path() + QStringLiteral("/bare_ok.git");
        const QString bareEvil = base.path() + QStringLiteral("/bare_evil.git");
        const QString work = base.path() + QStringLiteral("/work");
        QDir().mkpath(bareOk);
        QDir().mkpath(bareEvil);
        QDir().mkpath(work);

        auto git = [](const QString &cwd, const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(cwd);
            p.start(QStringLiteral("git"), args);
            return p.waitForFinished(10000) && p.exitCode() == 0;
        };
        QVERIFY(git(bareOk, {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("-b"), QStringLiteral("main")}));
        QVERIFY(git(bareEvil, {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("-b"), QStringLiteral("main")}));
        QVERIFY(git(work, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
        QVERIFY(git(work, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("t")}));
        QVERIFY(git(work, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@t")}));
        QVERIFY(git(work, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), bareOk}));
        writeBytes(work + QStringLiteral("/a.txt"), "v1\n");
        QVERIFY(git(work, {QStringLiteral("add"), QStringLiteral("a.txt")}));
        QVERIFY(git(work, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("v1")}));

        GitClient client;
        client.setContext(1, work, true);
        QVERIFY(spinUntil([&] { return client.lastStatus().isRepo; }, 4000));

        GitPushTarget resolved;
        bool gotTarget = false;
        client.resolvePushTarget([&](const GitPushTarget &t) {
            resolved = t;
            gotTarget = true;
        });
        QVERIFY(spinUntil([&] { return gotTarget; }, 4000));
        QVERIFY(resolved.ok);
        QCOMPARE(resolved.pushUrls, QStringList{bareOk});

        // Riconfigura origin -> bareEvil DOPO la conferma utente (finestra TOCTOU!)
        QVERIFY(git(work, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("--push"),
                           QStringLiteral("origin"), bareEvil}));

        bool pushDone = false, pushOk = false;
        QObject::connect(&client, &GitClient::pushFinished, &client, [&](bool ok, const QString &) {
            pushOk = ok;
            pushDone = true;
        });
        client.pushResolved(resolved);
        QVERIFY(spinUntil([&] { return pushDone; }, 6000));
        QVERIFY(pushOk);

        // Il commit DEVE essere arrivato su bareOk e MAI su bareEvil!
        QVERIFY(git(bareOk, {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("refs/heads/main")}));
        QVERIFY2(!git(bareEvil, {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("refs/heads/main")}),
                 "#15: git push è finito sul remoto riconfigurato invece dell'URL confermata!");
    }

    // E6 (#16): Due repository fratelli Linux il cui nome differisce solo per un LF finale:
    // rev-parse --show-toplevel rimuove SOLO il singolo LF terminatore emesso da git!
    void e6_git16_linuxDirNameWithTrailingNewlinePreserved()
    {
        QTemporaryDir base;
        const QString repoPlain = base.path() + QStringLiteral("/proj");
        const QString repoLf = base.path() + QStringLiteral("/proj\n");
        QDir().mkpath(repoPlain);
        QDir().mkpath(repoLf);

        auto git = [](const QString &cwd, const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(cwd);
            p.start(QStringLiteral("git"), args);
            return p.waitForFinished(10000) && p.exitCode() == 0;
        };
        QVERIFY(git(repoPlain, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
        QVERIFY(git(repoLf, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
        writeBytes(repoLf + QStringLiteral("/solo_lf.txt"), "ok\n");

        GitClient client;
        client.setContext(2, repoLf, true);
        QVERIFY(spinUntil([&] { return client.lastStatus().isRepo && !client.lastStatus().files.isEmpty(); }, 5000));
        QCOMPARE(client.workTreeRoot(), QDir(repoLf).canonicalPath());
        QVERIFY(client.lastStatus().files.first().relPath == QLatin1String("solo_lf.txt"));
    }

    // G1 (py1.sh): `lesto programma.py` aperto da solo senza progetto -> F5 DEVE eseguire
    // nella cartella del file (con o senza fiducia) e mostrare un errore chiaro se manca l'interprete!
    // Nessuna scorciatoia della finestra può appartenere a due azioni: Qt le considera ambigue e non ne esegue nessuna
    // (è successo con Ctrl+W e con F5).
    // Aprire un file su una riga precisa (es. risultato di ricerca) e spostarsi nel terminale prima che la lettura
    // asincrona finisca: il completamento posiziona il cursore ma NON riporta il fuoco nell'editor.
    void openAtLineDoesNotStealFocusFromTerminal()
    {
        QTemporaryDir dir;
        const QString file = dir.path() + QStringLiteral("/lungo.py");
        QByteArray body;
        for (int i = 1; i <= 2000; ++i)
            body += "riga_" + QByteArray::number(i) + " = " + QByteArray::number(i) + "\n";
        writeBytes(file, body);

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&win));
        win.bottomPanel()->show();
        win.bottomPanel()->showView(BottomPanel::View::Terminal);

        win.openFile(file, true, false, 1500, 0);
        // L'utente passa subito al terminale: la lettura è ancora in coda.
        TerminalWidget *term = win.bottomPanel()->shellTerminal();
        term->setFocus();
        QCoreApplication::processEvents();
        QVERIFY(spinUntil([&] { return win.activeTab() && win.activeTab()->loadState == LoadState::Ready; }, 5000));
        QTest::qWait(50);
        int line = -1, col = -1;
        win.editor()->getCursorPosition(&line, &col);
        QCOMPARE(line, 1499);
        QVERIFY2(!win.editor()->hasFocus(), "La fine della lettura ha rubato il fuoco al terminale!");
        QVERIFY2(term->hasFocus() || term->isAncestorOf(QApplication::focusWidget()),
                 "Il fuoco doveva restare nel terminale.");
    }

    // «Pulisci» mentre il terminale sta ancora drenando l'output di un processo già terminato non deve perdere
    // la fine del processo (altrimenti la sequenza compila → esegui resta bloccata).
    void clearDuringDrainStillReportsProcessFinished()
    {
        QTemporaryDir dir;
        const QString done = dir.path() + QStringLiteral("/scritto");
        TerminalWidget term;
        term.resize(800, 400);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));
        bool finished = false;
        int code = -1;
        QObject::connect(&term, &TerminalWidget::processFinished, &term, [&](int c, bool) {
            finished = true;
            code = c;
        });
        // Molto output, poi un file segnale: da quel momento il processo ha scritto tutto e l'output è in coda.
        QVERIFY(term.startProcess(QStringLiteral("python3"),
                                  {QStringLiteral("-c"),
                                   QStringLiteral("import sys\nfor i in range(300000): sys.stdout.write('riga di output numero %d\\n' % i)\n"
                                                  "sys.stdout.flush()\nopen(sys.argv[1], 'w').close()\n"),
                                   done},
                                  dir.path()));
        QElapsedTimer t;
        t.start();
        int clears = 0;
        while (!finished && t.elapsed() < 30000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
            if (QFileInfo::exists(done) && term.isRunning()) {
                term.clearOutput(); // «Pulisci» durante il drenaggio finale
                ++clears;
            }
        }
        QVERIFY2(clears > 0, "Il test non ha raggiunto la fase di drenaggio.");
        QVERIFY2(finished, "Dopo «Pulisci» durante il drenaggio la fine del processo non è mai arrivata!");
        QCOMPARE(code, 0);
        QVERIFY(!term.isRunning());
    }

    void noAmbiguousWindowShortcuts()
    {
        MainWindow win;
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        QHash<QString, QString> owner;
        QStringList clashes;
        for (QAction *a : win.findChildren<QAction *>()) {
            if (a->shortcutContext() == Qt::WidgetShortcut || a->shortcutContext() == Qt::WidgetWithChildrenShortcut)
                continue;
            for (const QKeySequence &ks : a->shortcuts()) {
                if (ks.isEmpty())
                    continue;
                const QString key = ks.toString(QKeySequence::PortableText);
                const QString name = a->text().isEmpty() ? a->objectName() : a->text();
                if (owner.contains(key) && owner.value(key) != QString::number(quintptr(a)))
                    clashes << key + QStringLiteral(" (") + name + QStringLiteral(")");
                else
                    owner.insert(key, QString::number(quintptr(a)));
            }
        }
        QVERIFY2(clashes.isEmpty(), qPrintable(QStringLiteral("Scorciatoie ambigue: ") + clashes.join(QStringLiteral(", "))));
    }

    void g1_standalonePythonFileF5RunsWithoutProject()
    {
        QTemporaryDir dir;
        const QString soloDir = dir.path() + QStringLiteral("/solo");
        QVERIFY(QDir().mkpath(soloDir));
        const QString pyFile = soloDir + QStringLiteral("/programma.py");
        writeBytes(pyFile, "import os\nprint('CIAO_SOLO', 6*7, os.getcwd())\n");

        auto runStandalone = [&](bool trusted) {
            MainWindow win;
            win.resize(1000, 700);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.openFile(pyFile, trusted);
            QVERIFY(spinUntil([&] {
                return win.activeTab() && win.activeTab()->loadState == LoadState::Ready;
            }, 5000));

            QAction *runAct = nullptr;
            for (QAction *a : win.findChildren<QAction *>()) {
                if (a->shortcut() == QKeySequence(Qt::Key_F5)) {
                    runAct = a;
                    break;
                }
            }
            QVERIFY(runAct != nullptr);
            bool started = false;
            bool finished = false;
            int exitCode = -1;
            QObject::connect(win.runController(), &RunController::runStarted, &win, [&] { started = true; });
            QObject::connect(win.runController(), &RunController::runFinished, &win,
                             [&](int code, bool) {
                                 exitCode = code;
                                 finished = true;
                             });
            // Tasto reale sulla finestra: un trigger diretto non rileva una scorciatoia F5 ambigua.
            win.activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(&win));
            QTest::keyClick(win.editor(), Qt::Key_F5);
            QVERIFY2(spinUntil([&] { return finished; }, 8000),
                     "py1: F5 su file Python aperto da solo senza progetto non ha avviato l'esecuzione!");
            QVERIFY(started);
            QCOMPARE(exitCode, 0);
            const QString out = win.bottomPanel()->runTerminal()->plainText();
            QVERIFY2(out.contains(QStringLiteral("CIAO_SOLO 42")),
                     qPrintable(QStringLiteral("Output atteso mancante: ") + out));
            QVERIFY2(out.contains(QFileInfo(soloDir).canonicalFilePath()),
                     qPrintable(QStringLiteral("cwd errata nell'output: ") + out));
        };

        // 1) Senza fiducia esplicita (`lesto programma.py`)
        runStandalone(false);
        // 2) Con fiducia esplicita (`lesto --trust programma.py`)
        runStandalone(true);

        // 3) Interprete mancante: deve produrre un messaggio chiaro di errore
        const QString fakeFile = soloDir + QStringLiteral("/manca.py");
        writeBytes(fakeFile, "print(1)\n");
        const QString savedExec =
            LanguageRegistry::instance().configuredTool(QStringLiteral("python"), QStringLiteral("compiler"));
        LanguageRegistry::instance().setConfiguredTool(QStringLiteral("python"), QStringLiteral("compiler"),
                                                       QStringLiteral("/nonexistent/python_lesto_test_42"));
        auto restoreExec = qScopeGuard([&] {
            LanguageRegistry::instance().setConfiguredTool(QStringLiteral("python"), QStringLiteral("compiler"),
                                                           savedExec);
        });
        MainWindow winErr;
        winErr.resize(1000, 700);
        winErr.show();
        QVERIFY(QTest::qWaitForWindowExposed(&winErr));
        winErr.openFile(fakeFile, false);
        QVERIFY(spinUntil([&] { return winErr.activeTab() && winErr.activeTab()->loadState == LoadState::Ready; }, 5000));
        QString errMsg;
        QObject::connect(winErr.runController(), &RunController::runError, &winErr,
                         [&](const QString &m) { errMsg = m; });
        for (QAction *a : winErr.findChildren<QAction *>()) {
            if (a->shortcut() == QKeySequence(Qt::Key_F5)) {
                a->trigger();
                break;
            }
        }
        QVERIFY2(spinUntil([&] { return !errMsg.isEmpty(); }, 3000),
                 "Con interprete mancante su file singolo F5 deve mostrare un messaggio chiaro!");
        QVERIFY(errMsg.contains(QStringLiteral("Manca")));
    }

    // G2 (CRITICO + ALTO):
    // (a) Chiusura annullata (Scarta A, Annulla B): A rimane aperto e modificato e DEVE conservare la bozza su disco!
    // (b) Caso inverso: durante l'uscita confermata (Scarta), un worker lento NON può riscrivere la bozza dopo la rimozione!
    void g2_exitCancelKeepsDraftAndWorkerCannotResurrectDiscardedDraft()
    {
        QTemporaryDir proj;
        const QString fileA = proj.path() + QStringLiteral("/a.txt");
        const QString fileB = proj.path() + QStringLiteral("/b.txt");
        writeBytes(fileA, "origA\n");
        writeBytes(fileB, "origB\n");

        auto hasPersistedDraft = [](const QString &instId, const QString &draftId, const QByteArray &needle = {}) {
            const QDir dir(SessionManager::recoveryDir() + QLatin1Char('/') + instId);
            const auto metas = dir.entryInfoList({draftId + QStringLiteral("*.meta.json")}, QDir::Files);
            if (metas.isEmpty())
                return false;
            if (needle.isEmpty())
                return true;
            for (const QFileInfo &mi : metas) {
                QFile cf(mi.absoluteFilePath().left(mi.absoluteFilePath().size() - 10) + QStringLiteral(".content"));
                if (cf.open(QIODevice::ReadOnly) && cf.readAll().contains(needle))
                    return true;
            }
            return false;
        };

        // --- Parte A: Scarta A, Annulla B -> bozza di A DEVE sopravvivere su disco ---
        {
            MainWindow win;
            win.resize(900, 650);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.openFolder(proj.path(), true);
            win.documentController()->setDraftAutosaveIntervalsForTest(120, 500, 500);

            win.openFile(fileA, true);
            QVERIFY(spinUntil([&] {
                DocumentId id = win.documentController()->findByCanonicalPath(fileA);
                return id != 0 && win.documentController()->record(id)->loadState == LoadState::Ready;
            }, 4000));
            const DocumentId idA = win.documentController()->findByCanonicalPath(fileA);
            win.documentController()->record(idA)->editor->insert(QStringLiteral("TESTO_A_NON_SALVATO "));

            win.openFile(fileB, true);
            QVERIFY(spinUntil([&] {
                DocumentId id = win.documentController()->findByCanonicalPath(fileB);
                return id != 0 && win.documentController()->record(id)->loadState == LoadState::Ready;
            }, 4000));
            const DocumentId idB = win.documentController()->findByCanonicalPath(fileB);
            win.documentController()->record(idB)->editor->insert(QStringLiteral("TESTO_B_NON_SALVATO "));

            const QString instId = win.documentController()->instanceId();
            const QString draftA = win.documentController()->record(idA)->draftId;
            const QString draftB = win.documentController()->record(idB)->draftId;

            // Attendi che entrambe le bozze siano persistite dal worker
            QVERIFY(spinUntil([&] {
                return hasPersistedDraft(instId, draftA, "TESTO_A_NON_SALVATO") &&
                       hasPersistedDraft(instId, draftB, "TESTO_B_NON_SALVATO");
            }, 4000));

            // Chiudi finestra: Scarta (2) su A, Annulla (0) su B
            win.setCloseConfirmHookForTest([&](DocumentId docId, const QString &) {
                if (docId == idA)
                    return 2; // Scarta A
                return 0;     // Annulla B
            });
            QVERIFY(!win.close()); // Chiusura annullata!
            QVERIFY(win.isVisible());

            // Modifica solo B e attendi un nuovo autosalvataggio: A NON deve aver perso la bozza!
            win.documentController()->record(idB)->editor->insert(QStringLiteral("MOD2 "));
            QTest::qWait(350);

            QVERIFY2(hasPersistedDraft(instId, draftA, "TESTO_A_NON_SALVATO"),
                     "CRITICO: Scarta A + Annulla B ha cancellato la bozza di A rimasto aperto!");

            // Pulizia ordinata della finestra (Scarta entrambi)
            win.setCloseConfirmHookForTest([](DocumentId, const QString &) { return 2; });
            QVERIFY(win.close());
        }

        // --- Parte B: worker lento in corso durante uscita confermata -> bozza scartata NON ricompare ---
        {
            QString instId;
            QString draftA;
            {
                MainWindow win;
                win.resize(900, 650);
                win.show();
                QVERIFY(QTest::qWaitForWindowExposed(&win));
                win.openFolder(proj.path(), true);
                win.documentController()->setDraftAutosaveIntervalsForTest(60, 200, 500);
                win.documentController()->setDraftWorkerDelayForTest(250);

                win.openFile(fileA, true);
                QVERIFY(spinUntil([&] {
                    DocumentId id = win.documentController()->findByCanonicalPath(fileA);
                    return id != 0 && win.documentController()->record(id)->loadState == LoadState::Ready;
                }, 4000));
                const DocumentId idA = win.documentController()->findByCanonicalPath(fileA);
                instId = win.documentController()->instanceId();
                draftA = win.documentController()->record(idA)->draftId;

                // Avvia il worker asincrono con delay 250 ms
                win.documentController()->record(idA)->editor->insert(QStringLiteral("BOZZA_DA_SCARTARE_RACE "));
                QTest::qWait(110); // worker ora in esecuzione dentro il delay!

                // Medio: chiudere una scheda pulita (B) mentre A è nel worker lento NON deve attendere il worker!
                win.openFile(fileB, true);
                QVERIFY(spinUntil([&] {
                    DocumentId id = win.documentController()->findByCanonicalPath(fileB);
                    return id != 0 && win.documentController()->record(id)->loadState == LoadState::Ready;
                }, 4000));
                const DocumentId idB = win.documentController()->findByCanonicalPath(fileB);
                QElapsedTimer closeCleanTimer;
                closeCleanTimer.start();
                win.documentController()->closeDocument(idB, false);
                QVERIFY2(closeCleanTimer.elapsed() < 80,
                         qPrintable(QStringLiteral("Chiudere una scheda pulita ha atteso il worker bozze: %1 ms")
                                        .arg(closeCleanTimer.elapsed())));

                // Chiudi subito scegliendo Scarta (2) mentre il worker è in volo!
                win.setCloseConfirmHookForTest([](DocumentId, const QString &) { return 2; });
                QVERIFY(win.close());
                // Verifica dopo che il worker avrebbe terminato: la bozza scartata NON deve ricomparire!
                QTest::qWait(320);
                QVERIFY2(!hasPersistedDraft(instId, draftA),
                         "ALTO: il worker asincrono ha riscritto la bozza scartata DOPO closeEvent/removeDraft!");
            }
            // Anche dopo la distruzione, nessuna bozza orfana deve restare recuperabile
            const auto orphans = SessionManager::loadRecoverableDrafts(QStringLiteral("inst-next-probe"));
            for (const auto &d : orphans) {
                QVERIFY2(d.draftId != draftA, "Bozza scartata riapparsa come orfana al riavvio!");
            }
        }
    }

    // G4 (ALTO #15 + Medio): push Git immune a url.*.insteadOf / url.*.pushInsteadOf
    // introdotti dopo la conferma utente, e aggiornamento refs/remotes all'esatto commit pushato!
    void g4_gitPushImmuneToInsteadOfAndPinsExactCommitSha()
    {
        QTemporaryDir dir;
        const QString bareOk = dir.path() + QStringLiteral("/ok.git");
        const QString bareEvil = dir.path() + QStringLiteral("/evil.git");
        const QString barePre = dir.path() + QStringLiteral("/pre.git");
        const QString work = dir.path() + QStringLiteral("/work");
        QDir().mkpath(bareOk);
        QDir().mkpath(bareEvil);
        QDir().mkpath(barePre);
        QDir().mkpath(work);

        auto git = [](const QString &cwd, const QStringList &args, QString *out = nullptr) {
            QProcess p;
            p.setWorkingDirectory(cwd);
            p.start(QStringLiteral("git"), args);
            const bool ok = p.waitForFinished(10000) && p.exitCode() == 0;
            if (out)
                *out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
            return ok;
        };
        QVERIFY(git(bareOk, {QStringLiteral("init"), QStringLiteral("--bare")}));
        QVERIFY(git(bareEvil, {QStringLiteral("init"), QStringLiteral("--bare")}));
        QVERIFY(git(barePre, {QStringLiteral("init"), QStringLiteral("--bare")}));
        QVERIFY(git(work, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
        QVERIFY(git(work, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")}));
        QVERIFY(git(work, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@test.local")}));
        writeBytes(work + QStringLiteral("/a.txt"), "v1\n");
        QVERIFY(git(work, {QStringLiteral("add"), QStringLiteral("a.txt")}));
        QVERIFY(git(work, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("v1")}));
        QString sha1;
        QVERIFY(git(work, {QStringLiteral("rev-parse"), QStringLiteral("refs/heads/main")}, &sha1));
        QVERIFY(!sha1.isEmpty());
        QVERIFY(git(work, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), bareOk}));

        GitClient client;
        client.setContext(1, work, true);
        QVERIFY(spinUntil([&] { return client.lastStatus().isRepo && client.lastStatus().branch == QLatin1String("main"); }, 5000));

        // 1) Risolvi target per il prompt -> mostra bareOk
        GitPushTarget resolved;
        bool resolvedDone = false;
        client.resolvePushTarget([&](const GitPushTarget &t) {
            resolved = t;
            resolvedDone = true;
        });
        QVERIFY(spinUntil([&] { return resolvedDone; }, 5000));
        QVERIFY(resolved.ok);
        QCOMPARE(resolved.pushUrls, QStringList{bareOk});

        // 2) DOPO la conferma utente, inietta url.<bareEvil>.insteadOf e pushInsteadOf per bareOk!
        QVERIFY(git(work, {QStringLiteral("config"), QStringLiteral("url.%1.insteadOf").arg(bareEvil), bareOk}));
        QVERIFY(git(work, {QStringLiteral("config"), QStringLiteral("url.%1.pushInsteadOf").arg(bareEvil), bareOk}));

        bool pushDone = false, pushOk = false;
        QObject::connect(&client, &GitClient::pushFinished, &client, [&](bool ok, const QString &) {
            pushOk = ok;
            pushDone = true;
        });
        client.pushResolved(resolved);
        QVERIFY(spinUntil([&] { return pushDone; }, 6000));
        QVERIFY(pushOk);

        // Il commit DEVE arrivare su bareOk e MAI su bareEvil!
        QString okSha;
        QVERIFY2(git(bareOk, {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("refs/heads/main")}, &okSha),
                 "ALTO: il commit non è arrivato sulla destinazione confermata bareOk!");
        QCOMPARE(okSha, sha1);
        QVERIFY2(!git(bareEvil, {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("refs/heads/main")}),
                 "ALTO: url.*.insteadOf/pushInsteadOf ha deviato il push su bareEvil dopo la conferma utente!");
        QString trackedSha;
        QVERIFY(git(work, {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("refs/remotes/origin/main")}, &trackedSha));
        QCOMPARE(trackedSha, sha1);

        // 3) Regola pushInsteadOf preesistente PRIMA del prompt: resolvePushTarget deve già mostrare barePre!
        QVERIFY(git(work, {QStringLiteral("config"), QStringLiteral("--unset-all"), QStringLiteral("url.%1.insteadOf").arg(bareEvil)}));
        QVERIFY(git(work, {QStringLiteral("config"), QStringLiteral("--unset-all"), QStringLiteral("url.%1.pushInsteadOf").arg(bareEvil)}));
        QVERIFY(git(work, {QStringLiteral("config"), QStringLiteral("url.%1.pushInsteadOf").arg(barePre), bareOk}));
        GitPushTarget resolvedPre;
        bool preDone = false;
        client.resolvePushTarget([&](const GitPushTarget &t) {
            resolvedPre = t;
            preDone = true;
        });
        QVERIFY(spinUntil([&] { return preDone; }, 5000));
        QVERIFY(resolvedPre.ok);
        QCOMPARE(resolvedPre.pushUrls, QStringList{barePre});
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
    QApplication::setOrganizationName("LestoArchTest");
    QApplication::setApplicationName("LestoArchTest");
    // Queste prove riguardano l'anteprima mentre si scrive (il predefinito è "solo a richiesta").
    QSettings().setValue(QStringLiteral("latex/previewMode"), QStringLiteral("live"));
    ArchMigrationTests t;
    return QTest::qExec(&t, argc, argv);
}

#include "arch_migration_tests.moc"
