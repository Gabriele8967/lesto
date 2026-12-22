// Genera schermate reali ad alta risoluzione (1360x860) di tutte le viste principali
// dell'IDE in tema Chiaro e Scuro (programmazione, F5, split LaTeX, PDF bianco e invertito,
// pannello Git con spunta parziale e diff staged/unstaged, terminale, selettore linguaggi)
// per l'ispezione visiva della fase 5.

#include "BottomPanel.h"
#include "DiffView.h"
#include "GitClient.h"
#include "GitPanel.h"
#include "LatexEditor.h"
#include "MainWindow.h"
#include "PdfView.h"
#include "PreviewController.h"
#include "RunController.h"
#include "TerminalWidget.h"
#include "ThemeManager.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QSettings>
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

void writeFile(const QString &p, const QByteArray &data)
{
    QFile f(p);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(data);
}

void runGit(const QString &cwd, const QStringList &args)
{
    QProcess p;
    p.setWorkingDirectory(cwd);
    p.start(QStringLiteral("git"), args);
    p.waitForFinished(10000);
}
} // namespace

int main(int argc, char **argv)
{
    static QTemporaryDir home;
    qputenv("XDG_CACHE_HOME", (home.path() + "/cache").toUtf8());
    qputenv("XDG_CONFIG_HOME", (home.path() + "/config").toUtf8());
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    const QString outDir = qEnvironmentVariable("LESTO_SCREENSHOT_DIR", QStringLiteral("../.dev/screenshots"));
    QDir().mkpath(outDir);

    const QString tmpBase = QDir::cleanPath(QDir::currentPath() + QStringLiteral("/../.dev/tmp"));
    QDir().mkpath(tmpBase);
    qputenv("GIT_CEILING_DIRECTORIES", tmpBase.toUtf8());
    QTemporaryDir proj(tmpBase + QStringLiteral("/visual-XXXXXX"));
    QDir d(proj.path());
    d.mkpath(QStringLiteral("src"));

    writeFile(d.filePath("src/dfa.c"),
              "#include <stdio.h>\n\n"
              "int accepts_even_ones(const char *w) {\n"
              "    int state = 0;\n"
              "    for (int i = 0; w[i] != '\\0'; ++i) {\n"
              "        if (w[i] == '1') state = 1 - state;\n"
              "    }\n"
              "    return state == 0;\n"
              "}\n\n"
              "int main(void) {\n"
              "    const char *s = \"101101\";\n"
              "    printf(\"Parola %s -> %s\\n\", s, accepts_even_ones(s) ? \"ACCETTATA\" : \"RIFIUTATA\");\n"
              "    return 0;\n"
              "}\n");
    writeFile(d.filePath("test.py"),
              "def accepts_even_ones(word: str) -> bool:\n"
              "    return word.count('1') % 2 == 0\n\n"
              "print('Python:', accepts_even_ones('101101'))\n");
    QFile::copy(QStringLiteral(LESTO_SOURCE_SAMPLES_DIR "/dimostrazione.tex"), d.filePath("dimostrazione.tex"));
    QFile::copy(QStringLiteral(LESTO_SOURCE_SAMPLES_DIR "/riferimenti.bib"), d.filePath("riferimenti.bib"));

    runGit(proj.path(), {"init", "-q", "-b", "main"});
    runGit(proj.path(), {"config", "user.email", "demo@lesto.local"});
    runGit(proj.path(), {"config", "user.name", "Lesto Demo"});
    runGit(proj.path(), {"add", "."});
    runGit(proj.path(), {"commit", "-q", "-m", "Commit iniziale"});
    // Crea stato staged + unstaged (spunta parziale!)
    writeFile(d.filePath("src/dfa.c"),
              "#include <stdio.h>\n\n"
              "int accepts_even_ones(const char *w) {\n"
              "    int state = 0;\n"
              "    for (int i = 0; w[i] != '\\0'; ++i) {\n"
              "        if (w[i] == '1') state ^= 1;\n"
              "    }\n"
              "    return state == 0;\n"
              "}\n\n"
              "int main(void) {\n"
              "    const char *s = \"110011\";\n"
              "    printf(\"Parola %s -> %s\\n\", s, accepts_even_ones(s) ? \"ACCETTATA\" : \"RIFIUTATA\");\n"
              "    return 0;\n"
              "}\n");
    runGit(proj.path(), {"add", "src/dfa.c"});
    {
        QFile f(d.filePath("src/dfa.c"));
        if (f.open(QIODevice::WriteOnly | QIODevice::Append))
            f.write("\n// Riga aggiunta nel working tree (non ancora preparata)\n");
    }
    {
        QFile f(d.filePath("test.py"));
        if (f.open(QIODevice::WriteOnly | QIODevice::Append))
            f.write("# Modifica non preparata\n");
    }

    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("LestoVisual"));
    QApplication::setApplicationName(QStringLiteral("LestoVisual"));
    // Queste prove riguardano l'anteprima mentre si scrive (il predefinito è "solo a richiesta").
    QSettings().setValue(QStringLiteral("latex/previewMode"), QStringLiteral("live"));
    ThemeManager::instance().setMode(ThemeManager::Mode::Light);

    MainWindow win;
    win.resize(1360, 860);
    win.show();
    (void)QTest::qWaitForWindowExposed(&win);
    win.setAutoSaveBeforeRunForTest(true);

    auto grab = [&](const QString &name) {
        QTest::qWait(150);
        win.grab().save(QDir(outDir).filePath(name));
    };

    // 1. Tema Chiaro: albero file + editor C + esecuzione F5 completata
    win.openFolder(proj.path(), true);
    win.openFile(d.filePath("src/dfa.c"), true, false);
    spinUntil([&] { return win.fileLoaded(); }, 4000);
    RunRequest req;
    req.languageId = QStringLiteral("c");
    req.filePath = d.filePath("src/dfa.c");
    req.projectDir = proj.path();
    win.setBottomPanelVisible(true);
    win.runController()->run(req);
    spinUntil([&] { return !win.runController()->isRunning(); }, 10000);
    grab(QStringLiteral("01-light-code-run.png"));

    // 2. Tema Chiaro: LaTeX split con PDF compilato
    win.setBottomPanelVisible(false);
    win.openFile(d.filePath("dimostrazione.tex"), true, false);
    spinUntil([&] {
        return win.pdfView()->hasDocument() && win.preview()->state() == PreviewController::State::Idle &&
               win.pdfView()->visiblePagesReady();
    }, 20000);
    grab(QStringLiteral("02-light-latex-split.png"));

    // 3. Cambio ISTANTANEO a Tema Scuro senza riavvio: LaTeX split con pagina PDF BIANCA di default!
    ThemeManager::instance().setMode(ThemeManager::Mode::Dark);
    grab(QStringLiteral("03-dark-latex-white-pdf.png"));

    // 4. Tema Scuro: opzione Inverti pagina PDF attiva!
    win.pdfView()->setInvertPages(true);
    grab(QStringLiteral("04-dark-latex-inverted-pdf.png"));
    win.pdfView()->setInvertPages(false);

    // 5. Tema Scuro: codice C + pannello Git (spunta parziale) + Diff staged/unstaged + Terminale!
    win.openFile(d.filePath("src/dfa.c"), true, false);
    win.showSidebarView(MainWindow::SidebarView::Git);
    win.gitPanel()->refreshNow();
    spinUntil([&] { return win.gitPanel()->client()->lastStatus().modifiedCount() == 2; }, 5000);
    bool diffReady = false;
    QObject::connect(win.gitPanel()->client(), &GitClient::fileDiffReady, [&](const QString &, const QString &, const QString &) {
        diffReady = true;
    });
    win.gitPanel()->client()->requestFileDiff(QStringLiteral("src/dfa.c"), false);
    spinUntil([&] { return diffReady; }, 5000);
    win.setBottomPanelVisible(true);
    win.bottomPanel()->showView(BottomPanel::View::Terminal);
    QTest::qWait(250);
    win.bottomPanel()->shellTerminal()->sendText(QStringLiteral("echo 'Terminale Lesto attivo in modalita scura'\r"));
    QTest::qWait(300);
    grab(QStringLiteral("05-dark-code-git-diff-term.png"));

    return 0;
}
