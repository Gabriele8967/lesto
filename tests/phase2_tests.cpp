#include "BottomPanel.h"
#include "LatexEditor.h"
#include "LspClient.h"
#include "MainWindow.h"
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
} // namespace

class Phase2Tests : public QObject {
    Q_OBJECT
private slots:
    // 1. Prova interattiva C su foglio senza nome (scanf) + Python (input()) + compilazione fallita non avvia vecchio binario
    void interactiveCAndPythonAndCompileFailure()
    {
        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.setAutoSaveBeforeRunForTest(true);

        // Foglio senza nome in C con scanf (spec §1, §3, §4)
        win.setActiveTabLanguage("c");
        win.editor()->setText(
            "#include <stdio.h>\n"
            "int main(void) {\n"
            "    int x = 0;\n"
            "    printf(\"INSERISCI:\\n\");\n"
            "    fflush(stdout);\n"
            "    if (scanf(\"%d\", &x) == 1) printf(\"DOPPIO=%d\\n\", x * 2);\n"
            "    return 0;\n"
            "}\n");

        RunRequest req;
        req.languageId = "c";
        req.draftId = win.activeTab()->draftId;
        req.bufferText = win.editor()->utf8Text();
        win.setBottomPanelVisible(true);
        win.runController()->run(req);

        auto *runTerm = win.bottomPanel()->runTerminal();
        QVERIFY2(spinUntil([&] { return runTerm->plainText().contains("INSERISCI:"); }, 10000),
                 qPrintable(runTerm->plainText()));
        runTerm->sendText("21\n");
        QVERIFY2(spinUntil([&] { return !win.runController()->isRunning() && runTerm->plainText().contains("DOPPIO=42"); }, 8000),
                 qPrintable(runTerm->plainText()));
        QCOMPARE(win.runController()->lastExitCode(), 0);

        // Ora introduciamo un errore di sintassi nello stesso foglio C: il vecchio binario NON deve partire!
        win.editor()->setText("int main(void) { errore_di_sintassi }\n");
        req.bufferText = win.editor()->utf8Text();
        win.runController()->run(req);
        QVERIFY(spinUntil([&] { return !win.runController()->isRunning(); }, 10000));
        QVERIFY(win.runController()->lastExitCode() != 0);
        QVERIFY(!runTerm->plainText().contains("INSERISCI:"));
        QVERIFY(runTerm->plainText().contains("esecuzione annullata"));

        // Nuova prova in Python con input() interattivo (spec §1.2, §4)
        win.newUntitledTab("python");
        win.editor()->setText(
            "import sys\n"
            "print('NOME:', flush=True)\n"
            "s = input()\n"
            "print('CIAO_' + s.strip(), flush=True)\n");
        RunRequest pyReq;
        pyReq.languageId = "python";
        pyReq.draftId = win.activeTab()->draftId;
        pyReq.bufferText = win.editor()->utf8Text();
        win.runController()->run(pyReq);
        QVERIFY2(spinUntil([&] { return runTerm->plainText().contains("NOME:"); }, 8000),
                 qPrintable(runTerm->plainText()));
        runTerm->sendText("Automi\n");
        QVERIFY2(spinUntil([&] { return !win.runController()->isRunning() && runTerm->plainText().contains("CIAO_Automi"); }, 8000),
                 qPrintable(runTerm->plainText()));
    }

    // 2. Shell persistente sopravvive a nascondi/riapri e a Shift+F5 su programma flood continuo
    void persistentShellAndStopFloodAtFirstClick()
    {
        MainWindow win;
        win.resize(1200, 800);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        // Apri terminale: crea la shell persistente
        win.setBottomPanelVisible(true);
        win.bottomPanel()->showView(BottomPanel::View::Terminal);
        auto *shell = win.bottomPanel()->shellTerminal();
        QVERIFY(shell->isRunning());
        shell->sendText("export LESTO_SHELL_MARK=vivo123\r");
        QTest::qWait(150);

        // Nascondi e riapri: la shell resta viva e veloce!
        win.setBottomPanelVisible(false);
        QVERIFY(shell->isRunning());
        QElapsedTimer reopen;
        reopen.start();
        win.setBottomPanelVisible(true);
        const qint64 reopenMs = reopen.elapsed();
        QVERIFY2(reopenMs < 150, qPrintable(QString("reopen took %1 ms").arg(reopenMs)));

        // Avvia programma che stampa in continuazione (flood infinito + figlio) in Esecuzione
        win.newUntitledTab("python");
        win.editor()->setText(
            "import sys\n"
            "i = 0\n"
            "while True:\n"
            "    i += 1\n"
            "    print(f'flood_line_{i}')\n");
        RunRequest flood;
        flood.languageId = "python";
        flood.draftId = win.activeTab()->draftId;
        flood.bufferText = win.editor()->utf8Text();
        win.runController()->run(flood);

        auto *runTerm = win.bottomPanel()->runTerminal();
        QVERIFY(spinUntil([&] { return runTerm->plainText().contains("flood_line_"); }, 5000));
        QTest::qWait(250);

        // Shift+F5: ferma al primo clic senza chiudere la shell personale!
        QElapsedTimer stopTimer;
        stopTimer.start();
        win.stopExecution();
        QVERIFY(spinUntil([&] { return !win.runController()->isRunning(); }, 3000));
        QVERIFY(runTerm->visibleLineCount() <= TerminalWidget::kMaxScrollbackLines);

        // Verifica che la shell personale sia rimasta viva e conservi la variabile!
        QVERIFY(shell->isRunning());
        win.bottomPanel()->showView(BottomPanel::View::Terminal);
        shell->sendText("echo CHECK_$LESTO_SHELL_MARK\r");
        QVERIFY2(spinUntil([&] { return shell->plainText().contains("CHECK_vivo123"); }, 5000),
                 qPrintable(shell->plainText()));
    }

    // 3. Client LSP: mock JSON-RPC (UTF-16 emoji/accenti, scarto risposte tardive, no-move selezione, TexLab no-auto-build) + clangd reale
    void lspMockAndRealClangd()
    {
        QTemporaryDir proj;
        const QString mockScript = proj.path() + "/mock_lsp.py";
        {
            QFile f(mockScript);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(R"(#!/usr/bin/env python3
import json, sys

seen_texlab_no_build = False

def send(obj):
    body = json.dumps(obj).encode('utf-8')
    sys.stdout.buffer.write(f"Content-Length: {len(body)}\r\n\r\n".encode('ascii') + body)
    sys.stdout.buffer.flush()

while True:
    headers = {}
    line = sys.stdin.buffer.readline()
    if not line:
        break
    while line not in (b'\r\n', b'\n', b''):
        k, _, v = line.decode('ascii', 'ignore').partition(':')
        headers[k.strip().lower()] = v.strip()
        line = sys.stdin.buffer.readline()
    n = int(headers.get('content-length', '0'))
    if n <= 0:
        continue
    msg = json.loads(sys.stdin.buffer.read(n).decode('utf-8'))
    method = msg.get('method')
    mid = msg.get('id')
    if method == 'initialize':
        init_opts = msg.get('params', {}).get('initializationOptions', {})
        if init_opts.get('texlab', {}).get('build', {}).get('onSave') is False:
            seen_texlab_no_build = True
        send({'jsonrpc': '2.0', 'id': mid, 'result': {
            'capabilities': {'completionProvider': {}, 'hoverProvider': True, 'definitionProvider': True, 'positionEncoding': 'utf-16'}
        }})
    elif method == 'textDocument/didOpen':
        uri = msg['params']['textDocument']['uri']
        send({'jsonrpc': '2.0', 'method': 'textDocument/publishDiagnostics', 'params': {
            'uri': uri,
            'diagnostics': [{
                'range': {'start': {'line': 0, 'character': 8}, 'end': {'line': 0, 'character': 9}},
                'severity': 1,
                'message': 'diag_ok_utf16'
            }]
        }})
    elif method == 'textDocument/completion':
        pos = msg['params']['position']
        send({'jsonrpc': '2.0', 'id': mid, 'result': [
            {'label': f"lsp_col_{pos['character']}", 'detail': 'mock'},
            {'label': 'lsp_no_build_' + str(seen_texlab_no_build), 'detail': 'texlab_check'}
        ]})
    elif method == 'shutdown':
        send({'jsonrpc': '2.0', 'id': mid, 'result': None})
        break
)");
        }

        // a) Mock LSP con LaTeX: verifica texlab.build.onSave == false + conversione UTF-16 su "città 🚀 x"
        LspManager mgr;
        LspClient *c = mgr.startCustomClient("latex", proj.path(), "python3", {mockScript});
        QVERIFY(c != nullptr);
        QVERIFY(spinUntil([&] { return c->isInitialized(); }, 5000));

        QVector<EditorDiagnostic> gotDiags;
        connect(&mgr, &LspManager::diagnosticsReady, this, [&](const QString &, const QVector<EditorDiagnostic> &d) {
            gotDiags = d;
        });

        const QString docPath = proj.path() + "/doc.tex";
        const QByteArray utf8Text = QStringLiteral("città 🚀 x").toUtf8();
        c->didOpen(docPath, "latex", 1, utf8Text);
        QVERIFY(spinUntil([&] { return !gotDiags.isEmpty(); }, 5000));
        QCOMPARE(gotDiags.first().message, QString("diag_ok_utf16"));
        // UTF-16 col 8 su "città 🚀 x" -> byte 11!
        QCOMPARE(gotDiags.first().colStart, 11);

        QVector<LspCompletionItem> gotComp;
        connect(&mgr, &LspManager::completionReady, this,
                [&](const QString &, quint64, int, const QVector<LspCompletionItem> &items) { gotComp = items; });
        c->requestCompletion(docPath, 1, 11, 0, 11, utf8Text);
        QVERIFY(spinUntil([&] { return !gotComp.isEmpty(); }, 5000));
        QCOMPARE(gotComp.at(0).label, QString("lsp_col_8"));
        QCOMPARE(gotComp.at(1).label, QString("lsp_no_build_True"));

        // b) Verifica fusione LSP nell'editor senza spostare la selezione e scarto risposte tardive
        LatexEditor ed;
        ed.setLanguage("c");
        ed.resize(600, 300);
        ed.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ed));
        ed.setText("int alpha_uno = 1; int alpha_due = 2;\nalp");
        ed.setCursorPosition(1, 3);
        ed.triggerCompletion();
        QVERIFY(ed.completionVisible());
        QTest::keyClick(&ed, Qt::Key_Down); // seleziona la seconda voce (indice 1)
        const int rowBefore = ed.completionCurrentRow();
        QCOMPARE(rowBefore, 1);

        // Arriva risposta LSP per la revisione corrente: aggiunge voce ma NON sposta la selezione!
        ed.mergeLspCompletions(ed.revision(), ed.cursorPosition(), {{"alpha_lsp_extra", "alpha_lsp_extra", "LSP", 1}});
        QCOMPARE(ed.completionCurrentRow(), rowBefore);
        QVERIFY(ed.completionItems().contains("alpha_lsp_extra"));

        // Risposta tardiva (revisione vecchia): scartata!
        ed.mergeLspCompletions(ed.revision() - 1, ed.cursorPosition(), {{"alpha_tardiva", "alpha_tardiva", "LSP", 1}});
        QVERIFY(!ed.completionItems().contains("alpha_tardiva"));

        // c) Verifica reale con clangd se installato nel sistema
        if (!QStandardPaths::findExecutable("clangd").isEmpty()) {
            const QString cFile = proj.path() + "/demo.c";
            QFile cf(cFile);
            QVERIFY(cf.open(QIODevice::WriteOnly));
            cf.write("int main(void) { return variabile_inesistente; }\n");
            cf.close();

            LspClient *clangd = mgr.clientFor("c", proj.path());
            QVERIFY(clangd != nullptr);
            QVERIFY(spinUntil([&] { return clangd->isInitialized(); }, 8000));
            QVector<EditorDiagnostic> cDiags;
            connect(clangd, &LspClient::diagnosticsReady, this,
                    [&](const QString &p, const QVector<EditorDiagnostic> &d) {
                        if (p == cFile)
                            cDiags = d;
                    });
            clangd->didOpen(cFile, "c", 1, "int main(void) { return variabile_inesistente; }\n");
            QVERIFY(spinUntil([&] { return !cDiags.isEmpty(); }, 8000));
            QCOMPARE(cDiags.first().line, 1);
        }

        // d) LspManager mantiene al massimo 2 server attivi (attivo + 1 precedente)
        QVERIFY(mgr.activeServerCount() <= 2);
        mgr.shutdownAll();
        QCOMPARE(mgr.activeServerCount(), 0);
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
    QApplication::setOrganizationName("LestoPhase2Test");
    QApplication::setApplicationName("LestoPhase2Test");
    Phase2Tests t;
    return QTest::qExec(&t, argc, argv);
}

#include "phase2_tests.moc"
