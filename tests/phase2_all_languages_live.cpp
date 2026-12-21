// Verifica dal vivo della Fase 2 per TUTTI i linguaggi (C, Rust, Go, Python, LaTeX):
// programma interattivo via F5/RunController, arresto immediato mentre si continua a
// scrivere nell'editor, diagnostica reale e completamento reale dai server LSP:
// clangd, rust-analyzer, gopls, pyright-langserver e texlab.

#include "BottomPanel.h"
#include "LatexEditor.h"
#include "LspClient.h"
#include "MainWindow.h"
#include "PdfView.h"
#include "PreviewController.h"
#include "RunController.h"
#include "TerminalWidget.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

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

bool requireTool(const QString &exe, QString *missingMsg)
{
    if (!QStandardPaths::findExecutable(exe).isEmpty())
        return true;
    *missingMsg = QStringLiteral("Strumento non trovato nel PATH: %1").arg(exe);
    return false;
}

void writeFile(const QString &path, const QByteArray &data)
{
    QFileInfo fi(path);
    QDir().mkpath(fi.absolutePath());
    QFile f(path);
    QVERIFY2(f.open(QIODevice::WriteOnly), qPrintable(path));
    QCOMPARE(f.write(data), qint64(data.size()));
    f.close();
}

// Helper: avvia un programma continuo, digita nell'editor mentre gira, poi arresta con stopExecution().
void verifyStopWhileTyping(MainWindow &win, const RunRequest &loopReq, const QString &waitMarker,
                           const QString &commentPrefix)
{
    auto *runTerm = win.bottomPanel()->runTerminal();
    win.runController()->run(loopReq);
    QVERIFY2(spinUntil([&] { return runTerm->plainText().contains(waitMarker); }, 25000),
             qPrintable(runTerm->plainText()));

    // Continua a scrivere nell'editor mentre il programma stampa in esecuzione!
    const QString typed = commentPrefix + QStringLiteral(" scrittura_durante_esecuzione_ok");
    win.editor()->setFocus();
    win.editor()->setCursorPosition(0, 0);
    QTest::keyClicks(win.editor(), typed);
    QTest::keyClick(win.editor(), Qt::Key_Return);
    QTest::qWait(80);
    QVERIFY2(win.editor()->text().contains(typed), qPrintable(win.editor()->text()));

    // Arresta al primo colpo
    QElapsedTimer stopT;
    stopT.start();
    win.stopExecution();
    QVERIFY2(spinUntil([&] { return !win.runController()->isRunning(); }, 5000),
             qPrintable(QStringLiteral("Arresto non riuscito in %1 ms").arg(stopT.elapsed())));
    QVERIFY2(win.editor()->text().contains(typed), "Il testo digitato durante l'esecuzione è andato perso");
}

} // namespace

class Phase2AllLanguagesLive : public QObject {
    Q_OBJECT

private:
    bool m_strictAll = false;

private slots:
    void initTestCase()
    {
        m_strictAll = qEnvironmentVariableIntValue("LESTO_REQUIRE_ALL_LSP") != 0;
    }

    // ------------------------------------------------------------------ 1. C + clangd
    void liveC_InteractiveStopAndClangd()
    {
        QString miss;
        if (!requireTool("cc", &miss) || !requireTool("clangd", &miss)) {
            if (m_strictAll) QFAIL(qPrintable(miss));
            QSKIP(qPrintable(miss));
        }

        QTemporaryDir proj;
        const QString interactivePath = proj.path() + "/inter.c";
        writeFile(interactivePath,
                  "#include <stdio.h>\n"
                  "int main(void) {\n"
                  "    char nome[64] = {0};\n"
                  "    printf(\"PRONTO_C\\n\"); fflush(stdout);\n"
                  "    if (scanf(\"%63s\", nome) == 1) printf(\"ECO_C=%s\\n\", nome);\n"
                  "    return 0;\n"
                  "}\n");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.setAutoSaveBeforeRunForTest(true);
        win.setBottomPanelVisible(true);
        win.openFile(interactivePath, true, false);

        // a) Programma interattivo
        RunRequest req;
        req.languageId = "c";
        req.filePath = interactivePath;
        req.projectDir = proj.path();
        req.bufferText = win.editor()->utf8Text();
        win.runController()->run(req);
        auto *runTerm = win.bottomPanel()->runTerminal();
        QVERIFY2(spinUntil([&] { return runTerm->plainText().contains("PRONTO_C"); }, 15000),
                 qPrintable(runTerm->plainText()));
        runTerm->sendText("LestoC\n");
        QVERIFY2(spinUntil([&] { return !win.runController()->isRunning() && runTerm->plainText().contains("ECO_C=LestoC"); }, 10000),
                 qPrintable(runTerm->plainText()));

        // b) Arresto mentre continui a scrivere
        const QString loopPath = proj.path() + "/loop.c";
        writeFile(loopPath,
                  "#include <stdio.h>\n"
                  "#include <unistd.h>\n"
                  "int main(void) { for (int i=0;;++i) { printf(\"TICK_C_%d\\n\", i); fflush(stdout); usleep(30000); } }\n");
        win.openFile(loopPath, true, false);
        RunRequest loopReq;
        loopReq.languageId = "c";
        loopReq.filePath = loopPath;
        loopReq.projectDir = proj.path();
        loopReq.bufferText = win.editor()->utf8Text();
        verifyStopWhileTyping(win, loopReq, "TICK_C_", "//");

        // c) Diagnostica e completamento LSP reali con clangd
        const QString lspFile = proj.path() + "/lsp_demo.c";
        const QByteArray code =
            "struct Punto { int campo_x_clangd; int campo_y_clangd; };\n"
            "int f(struct Punto *p) {\n"
            "    int ok = p->campo_x_clangd;\n"
            "    return simbolo_inesistente_c + ok;\n"
            "}\n";
        writeFile(lspFile, code);

        LspManager mgr;
        LspClient *cl = mgr.clientFor("c", proj.path());
        QVERIFY(cl != nullptr);
        if (!spinUntil([&] { return cl->isInitialized(); }, 10000)) {
            // Strumento presente ma che non si avvia in questo ambiente (es. CI): errore solo in modalità rigorosa.
            if (m_strictAll)
                QFAIL("clangd non inizializzato");
            QSKIP("clangd presente nel PATH ma non inizializzato entro 10000 ms in questo ambiente");
        }

        QVector<EditorDiagnostic> diags;
        connect(cl, &LspClient::diagnosticsReady, this,
                [&](const QString &p, const QVector<EditorDiagnostic> &d) {
                    if (p == lspFile) diags = d;
                });
        cl->didOpen(lspFile, "c", 1, code);
        QVERIFY2(spinUntil([&] { return !diags.isEmpty(); }, 10000), "Nessuna diagnostica da clangd");

        // Completamento dopo "p->"
        const QByteArray compCode =
            "struct Punto { int campo_x_clangd; int campo_y_clangd; };\n"
            "int f(struct Punto *p) {\n"
            "    return p->\n"
            "}\n";
        cl->didChange(lspFile, 2, compCode);
        QVector<LspCompletionItem> items;
        connect(cl, &LspClient::completionReady, this,
                [&](const QString &p, quint64, int, const QVector<LspCompletionItem> &it) {
                    if (p == lspFile) items = it;
                });
        const QByteArray line2 = "    return p->";
        cl->requestCompletion(lspFile, 2, 0, 2, line2.size(), line2);
        QVERIFY2(spinUntil([&] { return !items.isEmpty(); }, 10000), "Nessun completamento da clangd");
        bool foundField = false;
        for (const auto &it : items) {
            if (it.label.contains("campo_x_clangd") || it.insertText.contains("campo_x_clangd"))
                foundField = true;
        }
        QVERIFY2(foundField, "clangd non ha suggerito campo_x_clangd");
        mgr.shutdownAll();
    }

    // ------------------------------------------------------------------ 2. Rust + rust-analyzer
    void liveRust_InteractiveStopAndRustAnalyzer()
    {
        QString miss;
        if (!requireTool("rustc", &miss) || !requireTool("cargo", &miss) || !requireTool("rust-analyzer", &miss)) {
            if (m_strictAll) QFAIL(qPrintable(miss));
            QSKIP(qPrintable(miss));
        }

        QTemporaryDir proj;
        writeFile(proj.path() + "/Cargo.toml",
                  "[package]\nname = \"demo_rust\"\nversion = \"0.1.0\"\nedition = \"2021\"\n");
        const QString mainRs = proj.path() + "/src/main.rs";
        writeFile(mainRs,
                  "use std::io::{self, Write};\n"
                  "fn main() {\n"
                  "    println!(\"PRONTO_RS\");\n"
                  "    io::stdout().flush().unwrap();\n"
                  "    let mut s = String::new();\n"
                  "    io::stdin().read_line(&mut s).unwrap();\n"
                  "    println!(\"ECO_RS={}\", s.trim());\n"
                  "}\n");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.setAutoSaveBeforeRunForTest(true);
        win.setBottomPanelVisible(true);
        win.openFile(mainRs, true, false);

        // a) Programma interattivo (Cargo)
        RunRequest req;
        req.languageId = "rust";
        req.filePath = mainRs;
        req.projectDir = proj.path();
        req.selectedTarget = "Cargo: predefinito";
        req.bufferText = win.editor()->utf8Text();
        win.runController()->run(req);
        auto *runTerm = win.bottomPanel()->runTerminal();
        QVERIFY2(spinUntil([&] { return runTerm->plainText().contains("PRONTO_RS"); }, 25000),
                 qPrintable(runTerm->plainText()));
        runTerm->sendText("LestoRust\n");
        QVERIFY2(spinUntil([&] { return !win.runController()->isRunning() && runTerm->plainText().contains("ECO_RS=LestoRust"); }, 15000),
                 qPrintable(runTerm->plainText()));

        // b) Arresto mentre continui a scrivere (file singolo rustc)
        const QString loopRs = proj.path() + "/loop.rs";
        writeFile(loopRs,
                  "use std::io::{self, Write};\n"
                  "use std::thread;\n"
                  "use std::time::Duration;\n"
                  "fn main() {\n"
                  "    for i in 0u64.. {\n"
                  "        println!(\"TICK_RS_{}\", i);\n"
                  "        let _ = io::stdout().flush();\n"
                  "        thread::sleep(Duration::from_millis(30));\n"
                  "    }\n"
                  "}\n");
        win.openFile(loopRs, true, false);
        RunRequest loopReq;
        loopReq.languageId = "rust";
        loopReq.filePath = loopRs;
        loopReq.projectDir = proj.path();
        loopReq.selectedTarget = "File corrente (rustc)";
        loopReq.bufferText = win.editor()->utf8Text();
        verifyStopWhileTyping(win, loopReq, "TICK_RS_", "//");

        // c) Diagnostica e completamento LSP reali con rust-analyzer
        const QByteArray rsDiagCode =
            "struct DatoRust { campo_valore_rs: i32 }\n"
            "fn main() {\n"
            "    let d = DatoRust { campo_valore_rs: 7 };\n"
            "    let _x: i32 = \"tipo_sbagliato\";\n"
            "    let _y = d.campo_valore_rs;\n"
            "}\n";
        writeFile(mainRs, rsDiagCode);

        LspManager mgr;
        LspClient *ra = mgr.clientFor("rust", proj.path());
        QVERIFY(ra != nullptr);
        if (!spinUntil([&] { return ra->isInitialized(); }, 15000)) {
            // Strumento presente ma che non si avvia in questo ambiente (es. CI): errore solo in modalità rigorosa.
            if (m_strictAll)
                QFAIL("rust-analyzer non inizializzato");
            QSKIP("rust-analyzer presente nel PATH ma non inizializzato entro 15000 ms in questo ambiente");
        }

        QVector<EditorDiagnostic> diags;
        connect(ra, &LspClient::diagnosticsReady, this,
                [&](const QString &p, const QVector<EditorDiagnostic> &d) {
                    if (p == mainRs && !d.isEmpty()) diags = d;
                });
        ra->didOpen(mainRs, "rust", 1, rsDiagCode);
        ra->didSave(mainRs);
        QVERIFY2(spinUntil([&] { return !diags.isEmpty(); }, 25000), "Nessuna diagnostica da rust-analyzer");

        // Completamento dopo "d."
        const QByteArray rsCompCode =
            "struct DatoRust { campo_valore_rs: i32 }\n"
            "fn main() {\n"
            "    let d = DatoRust { campo_valore_rs: 7 };\n"
            "    let _y = d.\n"
            "}\n";
        ra->didChange(mainRs, 2, rsCompCode);
        QVector<LspCompletionItem> items;
        connect(ra, &LspClient::completionReady, this,
                [&](const QString &p, quint64, int, const QVector<LspCompletionItem> &it) {
                    if (p == mainRs && !it.isEmpty()) items = it;
                });
        // rust-analyzer potrebbe stare finendo l'indicizzazione iniziale del workspace: ritenta fino a 15 s
        const QByteArray line3 = "    let _y = d.";
        QElapsedTimer retry;
        retry.start();
        bool foundField = false;
        while (retry.elapsed() < 20000 && !foundField) {
            items.clear();
            ra->requestCompletion(mainRs, 2, 0, 3, line3.size(), line3);
            spinUntil([&] { return !items.isEmpty(); }, 2000);
            for (const auto &it : items) {
                if (it.label.contains("campo_valore_rs") || it.insertText.contains("campo_valore_rs"))
                    foundField = true;
            }
            if (!foundField) QTest::qWait(400);
        }
        QVERIFY2(foundField, "rust-analyzer non ha suggerito campo_valore_rs");
        mgr.shutdownAll();
    }

    // ------------------------------------------------------------------ 3. Go + gopls
    void liveGo_InteractiveStopAndGopls()
    {
        QString miss;
        if (!requireTool("go", &miss) || !requireTool("gopls", &miss)) {
            if (m_strictAll) QFAIL(qPrintable(miss));
            QSKIP(qPrintable(miss));
        }

        QTemporaryDir proj;
        writeFile(proj.path() + "/go.mod", "module demo_go\n\ngo 1.22\n");
        const QString mainGo = proj.path() + "/main.go";
        writeFile(mainGo,
                  "package main\n"
                  "import \"fmt\"\n"
                  "func main() {\n"
                  "    fmt.Println(\"PRONTO_GO\")\n"
                  "    var s string\n"
                  "    fmt.Scanln(&s)\n"
                  "    fmt.Println(\"ECO_GO=\" + s)\n"
                  "}\n");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.setAutoSaveBeforeRunForTest(true);
        win.setBottomPanelVisible(true);
        win.openFile(mainGo, true, false);

        // a) Programma interattivo (go run .)
        RunRequest req;
        req.languageId = "go";
        req.filePath = mainGo;
        req.projectDir = proj.path();
        req.selectedTarget = "Pacchetto corrente (go run .)";
        req.bufferText = win.editor()->utf8Text();
        win.runController()->run(req);
        auto *runTerm = win.bottomPanel()->runTerminal();
        QVERIFY2(spinUntil([&] { return runTerm->plainText().contains("PRONTO_GO"); }, 25000),
                 qPrintable(runTerm->plainText()));
        runTerm->sendText("LestoGo\n");
        QVERIFY2(spinUntil([&] { return !win.runController()->isRunning() && runTerm->plainText().contains("ECO_GO=LestoGo"); }, 15000),
                 qPrintable(runTerm->plainText()));

        // b) Arresto mentre continui a scrivere
        writeFile(mainGo,
                  "package main\n"
                  "import (\"fmt\"; \"time\")\n"
                  "func main() {\n"
                  "    for i := 0; ; i++ {\n"
                  "        fmt.Printf(\"TICK_GO_%d\\n\", i)\n"
                  "        time.Sleep(30 * time.Millisecond)\n"
                  "    }\n"
                  "}\n");
        win.openFile(mainGo, true, false);
        RunRequest loopReq;
        loopReq.languageId = "go";
        loopReq.filePath = mainGo;
        loopReq.projectDir = proj.path();
        loopReq.selectedTarget = "File corrente";
        loopReq.bufferText = win.editor()->utf8Text();
        verifyStopWhileTyping(win, loopReq, "TICK_GO_", "//");

        // c) Diagnostica e completamento LSP reali con gopls
        const QByteArray goDiagCode =
            "package main\n"
            "type DatoGo struct { CampoValoreGo int }\n"
            "func main() {\n"
            "    d := DatoGo{CampoValoreGo: 5}\n"
            "    _ = d.CampoValoreGo + simbolo_inesistente_go\n"
            "}\n";
        writeFile(mainGo, goDiagCode);

        LspManager mgr;
        LspClient *gp = mgr.clientFor("go", proj.path());
        QVERIFY(gp != nullptr);
        if (!spinUntil([&] { return gp->isInitialized(); }, 15000)) {
            // Strumento presente ma che non si avvia in questo ambiente (es. CI): errore solo in modalità rigorosa.
            if (m_strictAll)
                QFAIL("gopls non inizializzato");
            QSKIP("gopls presente nel PATH ma non inizializzato entro 15000 ms in questo ambiente");
        }

        QVector<EditorDiagnostic> diags;
        connect(gp, &LspClient::diagnosticsReady, this,
                [&](const QString &p, const QVector<EditorDiagnostic> &d) {
                    if (p == mainGo && !d.isEmpty()) diags = d;
                });
        gp->didOpen(mainGo, "go", 1, goDiagCode);
        QVERIFY2(spinUntil([&] { return !diags.isEmpty(); }, 20000), "Nessuna diagnostica da gopls");

        const QByteArray goCompCode =
            "package main\n"
            "type DatoGo struct { CampoValoreGo int }\n"
            "func main() {\n"
            "    d := DatoGo{CampoValoreGo: 5}\n"
            "    _ = d.\n"
            "}\n";
        gp->didChange(mainGo, 2, goCompCode);
        QVector<LspCompletionItem> items;
        connect(gp, &LspClient::completionReady, this,
                [&](const QString &p, quint64, int, const QVector<LspCompletionItem> &it) {
                    if (p == mainGo && !it.isEmpty()) items = it;
                });
        const QByteArray line4 = "    _ = d.";
        gp->requestCompletion(mainGo, 2, 0, 4, line4.size(), line4);
        QVERIFY2(spinUntil([&] { return !items.isEmpty(); }, 15000), "Nessun completamento da gopls");
        bool foundField = false;
        for (const auto &it : items) {
            if (it.label.contains("CampoValoreGo") || it.insertText.contains("CampoValoreGo"))
                foundField = true;
        }
        QVERIFY2(foundField, "gopls non ha suggerito CampoValoreGo");
        mgr.shutdownAll();
    }

    // ------------------------------------------------------------------ 4. Python + pyright-langserver
    void livePython_InteractiveStopAndPyright()
    {
        QString miss;
        if (!requireTool("python3", &miss) || !requireTool("pyright-langserver", &miss)) {
            if (m_strictAll) QFAIL(qPrintable(miss));
            QSKIP(qPrintable(miss));
        }

        QTemporaryDir proj;
        const QString appPy = proj.path() + "/app.py";
        writeFile(appPy,
                  "print('PRONTO_PY', flush=True)\n"
                  "s = input()\n"
                  "print('ECO_PY=' + s.strip(), flush=True)\n");

        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.setAutoSaveBeforeRunForTest(true);
        win.setBottomPanelVisible(true);
        win.openFile(appPy, true, false);

        // a) Programma interattivo
        RunRequest req;
        req.languageId = "python";
        req.filePath = appPy;
        req.projectDir = proj.path();
        req.bufferText = win.editor()->utf8Text();
        win.runController()->run(req);
        auto *runTerm = win.bottomPanel()->runTerminal();
        QVERIFY2(spinUntil([&] { return runTerm->plainText().contains("PRONTO_PY"); }, 10000),
                 qPrintable(runTerm->plainText()));
        runTerm->sendText("LestoPy\n");
        QVERIFY2(spinUntil([&] { return !win.runController()->isRunning() && runTerm->plainText().contains("ECO_PY=LestoPy"); }, 10000),
                 qPrintable(runTerm->plainText()));

        // b) Arresto mentre continui a scrivere
        const QString loopPy = proj.path() + "/loop.py";
        writeFile(loopPy,
                  "import time\n"
                  "i = 0\n"
                  "while True:\n"
                  "    print(f'TICK_PY_{i}', flush=True)\n"
                  "    i += 1\n"
                  "    time.sleep(0.03)\n");
        win.openFile(loopPy, true, false);
        RunRequest loopReq;
        loopReq.languageId = "python";
        loopReq.filePath = loopPy;
        loopReq.projectDir = proj.path();
        loopReq.bufferText = win.editor()->utf8Text();
        verifyStopWhileTyping(win, loopReq, "TICK_PY_", "#");

        // c) Diagnostica e completamento LSP reali con pyright-langserver
        const QByteArray pyDiagCode =
            "class DatoPy:\n"
            "    def __init__(self) -> None:\n"
            "        self.campo_valore_py: int = 42\n"
            "d = DatoPy()\n"
            "x: int = 'tipo_errato_py'\n"
            "y = variabile_inesistente_py\n";
        writeFile(appPy, pyDiagCode);

        LspManager mgr;
        LspClient *py = mgr.clientFor("python", proj.path());
        QVERIFY(py != nullptr);
        if (!spinUntil([&] { return py->isInitialized(); }, 15000)) {
            // Strumento presente ma che non si avvia in questo ambiente (es. CI): errore solo in modalità rigorosa.
            if (m_strictAll)
                QFAIL("pyright-langserver non inizializzato");
            QSKIP("pyright-langserver presente nel PATH ma non inizializzato entro 15000 ms in questo ambiente");
        }

        QVector<EditorDiagnostic> diags;
        connect(py, &LspClient::diagnosticsReady, this,
                [&](const QString &p, const QVector<EditorDiagnostic> &d) {
                    if (p == appPy && !d.isEmpty()) diags = d;
                });
        py->didOpen(appPy, "python", 1, pyDiagCode);
        QVERIFY2(spinUntil([&] { return !diags.isEmpty(); }, 15000), "Nessuna diagnostica da pyright");

        const QByteArray pyCompCode =
            "class DatoPy:\n"
            "    def __init__(self) -> None:\n"
            "        self.campo_valore_py: int = 42\n"
            "d = DatoPy()\n"
            "d.\n";
        py->didChange(appPy, 2, pyCompCode);
        QVector<LspCompletionItem> items;
        connect(py, &LspClient::completionReady, this,
                [&](const QString &p, quint64, int, const QVector<LspCompletionItem> &it) {
                    if (p == appPy && !it.isEmpty()) items = it;
                });
        const QByteArray line4 = "d.";
        py->requestCompletion(appPy, 2, 0, 4, line4.size(), line4);
        QVERIFY2(spinUntil([&] { return !items.isEmpty(); }, 15000), "Nessun completamento da pyright");
        bool foundAttr = false;
        for (const auto &it : items) {
            if (it.label.contains("campo_valore_py") || it.insertText.contains("campo_valore_py"))
                foundAttr = true;
        }
        QVERIFY2(foundAttr, "pyright non ha suggerito campo_valore_py");
        mgr.shutdownAll();
    }

    // ------------------------------------------------------------------ 5. LaTeX + texlab
    void liveLatex_PreviewAndTexLab()
    {
        QString miss;
        if (!requireTool("pdflatex", &miss) || !requireTool("texlab", &miss)) {
            if (m_strictAll) QFAIL(qPrintable(miss));
            QSKIP(qPrintable(miss));
        }

        QTemporaryDir proj;
        const QString docTex = proj.path() + "/doc.tex";
        const QByteArray validTex =
            "\\documentclass{article}\n"
            "\\begin{document}\n"
            "\\section{Introduzione}\\label{sec:intro_texlab}\n"
            "Testo di prova.\n"
            "\\end{document}\n";
        writeFile(docTex, validTex);

        // a) Anteprima reale via PreviewController (nessuna doppia compilazione)
        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openFile(docTex, true, false);
        QVERIFY2(spinUntil([&] {
                     return win.pdfView()->hasDocument() &&
                            win.preview()->state() == PreviewController::State::Idle;
                 }, 15000),
                 "Anteprima LaTeX non prodotta");

        // b) Diagnostica e completamento reali con texlab (con build.onSave=false)
        const QByteArray brokenTex =
            "\\documentclass{article}\n"
            "\\begin{document}\n"
            "\\section{Introduzione}\\label{sec:intro_texlab}\n"
            "\\begin{itemize}\n"
            "\\item Uno\n"
            "\\end{enumerate}\n"
            "\\end{document}\n";
        writeFile(docTex, brokenTex);

        LspManager mgr;
        LspClient *tl = mgr.clientFor("latex", proj.path());
        QVERIFY(tl != nullptr);
        if (!spinUntil([&] { return tl->isInitialized(); }, 10000)) {
            // Strumento presente ma che non si avvia in questo ambiente (es. CI): errore solo in modalità rigorosa.
            if (m_strictAll)
                QFAIL("texlab non inizializzato");
            QSKIP("texlab presente nel PATH ma non inizializzato entro 10000 ms in questo ambiente");
        }

        QVector<EditorDiagnostic> diags;
        connect(tl, &LspClient::diagnosticsReady, this,
                [&](const QString &p, const QVector<EditorDiagnostic> &d) {
                    if (p == docTex && !d.isEmpty()) diags = d;
                });
        tl->didOpen(docTex, "latex", 1, brokenTex);
        tl->didSave(docTex);
        QVERIFY2(spinUntil([&] { return !diags.isEmpty(); }, 10000), "Nessuna diagnostica da texlab");
        // Verifica che texlab NON abbia creato doc.pdf nella cartella sorgente!
        QVERIFY2(!QFileInfo::exists(proj.path() + "/doc.pdf"),
                 "texlab ha avviato una compilazione automatica sul salvataggio nonostante build.onSave=false!");

        // Completamento reale di \ref{sec:...} da texlab
        const QByteArray compTex =
            "\\documentclass{article}\n"
            "\\begin{document}\n"
            "\\section{Introduzione}\\label{sec:intro_texlab}\n"
            "Vedi \\ref{sec:\n"
            "\\end{document}\n";
        tl->didChange(docTex, 2, compTex);
        QVector<LspCompletionItem> items;
        connect(tl, &LspClient::completionReady, this,
                [&](const QString &p, quint64, int, const QVector<LspCompletionItem> &it) {
                    if (p == docTex && !it.isEmpty()) items = it;
                });
        const QByteArray line3 = "Vedi \\ref{sec:";
        tl->requestCompletion(docTex, 2, 0, 3, line3.size(), line3);
        QVERIFY2(spinUntil([&] { return !items.isEmpty(); }, 10000), "Nessun completamento da texlab");
        bool foundLabel = false;
        for (const auto &it : items) {
            if (it.label.contains("sec:intro_texlab") || it.insertText.contains("sec:intro_texlab"))
                foundLabel = true;
        }
        QVERIFY2(foundLabel, "texlab non ha suggerito l'etichetta sec:intro_texlab");
        mgr.shutdownAll();
    }
};

QTEST_MAIN(Phase2AllLanguagesLive)
#include "phase2_all_languages_live.moc"
