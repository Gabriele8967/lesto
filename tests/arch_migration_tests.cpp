// Suite di regressione per i 25 problemi di revisione-codex.md e il piano docs/ARCHITETTURA.md.
// Ogni passo aggiunge prima test che falliscono, poi la correzione architetturale.

#include "FileExplorer.h"
#include "LatexEditor.h"
#include "MainWindow.h"
#include "SessionManager.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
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
        // Simula main.cpp: apre il file da riga di comando e recupera bozze
        win.openFile(file, true, false);
        win.recoverDraftsIfAny();
        // Attende che eventuali callback asincroni del caricamento dal disco completino!
        QTest::qWait(400);

        QVERIFY(win.editor() != nullptr);
        QVERIFY2(win.editor()->text().contains("BOZZA_RECUPERATA_DOC1"),
                 qPrintable("La bozza è stata sovrascritta dal caricamento asincrono: " + win.editor()->text()));
        QVERIFY2(win.editor()->isModified(), "La scheda con bozza recuperata deve restare modificata");
    }

    // #3: File illeggibile (chmod 200) resta readOnly e NON può essere sovrascritto con 0 byte!
    void doc3_unreadableFileStaysReadOnlyUnsavable()
    {
        QTemporaryDir proj;
        const QString file = proj.path() + "/segreto.py";
        writeBytes(file, "contenuto importante\n");
        QCOMPARE(::chmod(file.toLocal8Bit().constData(), 0200), 0);

        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFile(file, true, false);
        QTest::qWait(350);

        QVERIFY2(win.editor()->isReadOnly(), "Un file illeggibile deve restare in sola lettura!");
        QVERIFY2(!win.saveTab(win.activeTabIndex(), false), "saveTab su file illeggibile deve essere rifiutato!");

        ::chmod(file.toLocal8Bit().constData(), 0600);
        QCOMPARE(readBytes(file), QByteArray("contenuto importante\n"));
    }

    // #7: Dopo trascinamento (riordino) delle schede, Salva agisce sulla scheda visibile, non su un altro file!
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
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("int a = 1;"); }, 3000));
        win.openFile(fB, true, false);
        QVERIFY(spinUntil([&] { return win.editor()->text().contains("int b = 2;"); }, 3000));

        // Scambia le schede trascinando tab 0 -> 1 (come fa Qt su tabsMovable!)
        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        tabs->tabBar()->moveTab(0, 1);
        QTest::qWait(50);

        // Attiva scheda visiva 0 (ora è b.c!), modifica e salva
        tabs->setCurrentIndex(0);
        QTest::qWait(50);
        QVERIFY2(win.editor()->text().contains("int b = 2;"), qPrintable(win.editor()->text()));
        win.editor()->setText("int b = 999;\n");
        QVERIFY(win.saveTab(0, false));

        QCOMPARE(readBytes(fB), QByteArray("int b = 999;\n"));
        QCOMPARE(readBytes(fA), QByteArray("int a = 1;\n"));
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

    // #2: Salva con nome senza estensione -> aggiungendo .py coincide con un file esistente:
    // DEVE chiedere conferma sul percorso finale (needsOverwriteConfirm) e NON sovrascrivere in silenzio!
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

        // Passa percorso SENZA estensione (".../pippo") con allowOverwriteNewPath=false:
        // appendDefaultExtensionIfMissing produce ".../pippo.py", che esiste già -> DEVE bloccarsi!
        const QString withoutExt = proj.path() + "/pippo";
        const auto res1 = win.saveTabDirect(win.activeTabIndex(), withoutExt, std::nullopt, false);
        QVERIFY(!res1.ok);
        QVERIFY2(res1.needsOverwriteConfirm, "Deve richiedere conferma sovrascrittura sul percorso finale pippo.py!");
        QCOMPARE(res1.finalTargetPath, QFileInfo(existingPy).absoluteFilePath());
        QCOMPARE(readBytes(existingPy), QByteArray("originale_prezioso = True\n"));

        // Con conferma esplicita (allowOverwriteNewPath=true) invece salva su pippo.py
        const auto res2 = win.saveTabDirect(win.activeTabIndex(), withoutExt, std::nullopt, true);
        QVERIFY(res2.ok);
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

    // #12: Digitazione continua senza mai una pausa di 800 ms deve comunque persistere la bozza entro max-wait (5 s)!
    void draft12_continuousTypingPersistsWithinMaxWait()
    {
        SessionManager::clearAllDrafts();
        MainWindow win;
        win.resize(1000, 700);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.editor()->setFocus();

        // Digita un carattere ogni 250 ms per 5,75 s (23 battute: mai una pausa >= 800 ms)
        for (int i = 0; i < 23; ++i) {
            QTest::keyClick(win.editor(), Qt::Key_A);
            QTest::qWait(250);
        }

        const QDir instRec(SessionManager::recoveryDir() + '/' + win.instanceId());
        const QStringList files = instRec.entryList(QDir::Files);
        QVERIFY2(!files.isEmpty(),
                 "Nessuna bozza salvata su disco durante 5,75 s di digitazione continua (manca max-wait timer)!");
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
        for (const auto &ts : sess.tabs) {
            if (ts.filePath == QFileInfo(newFile).absoluteFilePath())
                sessionPointsToNew = true;
        }
        QVERIFY2(draftPointsToNew, "I metadati della bozza su disco puntano ancora al vecchio percorso!");
        QVERIFY2(sessionPointsToNew, "La sessione su disco punta ancora al vecchio percorso!");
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
    ArchMigrationTests t;
    return QTest::qExec(&t, argc, argv);
}

#include "arch_migration_tests.moc"
