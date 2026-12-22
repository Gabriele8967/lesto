// Suite guidata da tabella per riconoscimento linguaggio, evidenziazione token,
// indentazione automatica, rientro elettrico, chiusura automatica, Ctrl+/,
// .editorconfig, incolla fedele e singolo annullamento (Richiesta 4).

#include "AutoIndent.h"
#include "CodeLexer.h"
#include "LanguageDetector.h"
#include "LanguageProfile.h"
#include "LatexEditor.h"
#include "MainWindow.h"
#include "ThemeManager.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QTemporaryDir>
#include <QtConcurrent/QtConcurrentRun>
#include <QTest>
#include <atomic>
#include <Qsci/qscilexerpython.h>

namespace {

void writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
    QCOMPARE(f.write(data), qint64(data.size()));
    f.close();
}

int styleAtSubstring(LatexEditor &ed, const QString &needle)
{
    ed.SendScintilla(QsciScintillaBase::SCI_COLOURISE, 0, -1);
    const QByteArray full = ed.utf8Text();
    const int idx = full.indexOf(needle.toUtf8());
    if (idx < 0)
        return -1;
    return int(ed.SendScintilla(QsciScintillaBase::SCI_GETSTYLEAT, idx));
}

int distinctNonZeroStyles(LatexEditor &ed)
{
    ed.SendScintilla(QsciScintillaBase::SCI_COLOURISE, 0, -1);
    const int len = int(ed.SendScintilla(QsciScintillaBase::SCI_GETLENGTH));
    QSet<int> styles;
    for (int i = 0; i < len; ++i) {
        const int st = int(ed.SendScintilla(QsciScintillaBase::SCI_GETSTYLEAT, i));
        if (st != 0)
            styles.insert(st);
    }
    return styles.size();
}

} // namespace

class LanguageIndentTests : public QObject {
    Q_OBJECT

private slots:
    // ------------------------------------------------------------------ 1. Riconoscimento linguaggio (tabella)
    void languageDetectionTable()
    {
        struct Case {
            const char *fileName;
            const char *content;
            const char *expectedId;
        };
        const QList<Case> cases{
            // Estensioni di tutti i linguaggi integrati e nuovi
            {"a.c", "int main(void){}", "c"},
            {"a.cpp", "int main(){}", "cpp"},
            {"a.rs", "fn main(){}", "rust"},
            {"a.go", "package main", "go"},
            {"a.py", "print(1)", "python"},
            {"a.tex", "\\documentclass{article}", "latex"},
            {"A.java", "class A {}", "java"},
            {"App.kt", "fun main() {}", "kotlin"},
            {"Program.cs", "class P {}", "csharp"},
            {"index.php", "<?php echo 1;", "php"},
            {"script.lua", "print(1)", "lua"},
            {"tool.pl", "use strict;", "perl"},
            {"stats.R", "x <- 1", "r"},
            {"app.swift", "print(1)", "swift"},
            {"main.dart", "void main() {}", "dart"},
            {"Main.scala", "object Main {}", "scala"},
            {"Main.hs", "main = putStrLn \"hi\"", "haskell"},
            {"boot.s", ".text\nmov %eax, %ebx", "assembly"},
            {"boot.asm", "mov eax, ebx", "assembly"},
            {"config.toml", "[pkg]\nname = \"a\"", "toml"},
            {"settings.ini", "[sec]\nk = v", "ini"},
            {"rules.mk", "all:\n\techo ok", "makefile"},
            {"app.dockerfile", "FROM ubuntu:24.04", "dockerfile"},
            {"deploy.ps1", "Write-Output 1", "powershell"},
            {"app.js", "const x = 1;", "javascript"},
            {"app.ts", "interface A { x: number }", "typescript"},
            {"run.sh", "echo hi", "bash"},
            {"app.rb", "puts 1", "ruby"},
            {"query.sql", "SELECT 1;", "sql"},
            {"defs.cmake", "project(X)", "cmake"},
            {"data.json", "{\"a\": 1}", "json"},
            {"ci.yml", "name: CI", "yaml"},
            {"doc.md", "# Titolo", "markdown"},
            {"page.html", "<div>ok</div>", "html"},
            {"style.css", "body { color: red; }", "css"},
            {"layout.xml", "<root/>", "xml"},
            // Nomi file speciali
            {"Makefile", "all:\n\techo hi", "makefile"},
            {"GNUmakefile", "all:\n\techo hi", "makefile"},
            {"Dockerfile", "FROM alpine", "dockerfile"},
            {"Dockerfile.prod", "FROM alpine", "dockerfile"},
            {"Containerfile", "FROM alpine", "dockerfile"},
            {"CMakeLists.txt", "project(Demo)", "cmake"},
            {".bashrc", "export PATH=$PATH", "bash"},
            {".zshrc", "export Z=1", "bash"},
            {".editorconfig", "root = true", "ini"},
            {".gitconfig", "[user]\nname = x", "ini"},
            {"Cargo.toml", "[package]", "toml"},
            {"Rakefile", "task :default", "ruby"},
            // Shebang su file senza estensione
            {"script", "#!/usr/bin/env python3\nprint(1)\n", "python"},
            {"script_s", "#!/usr/bin/env -S python3 -u\nprint(1)\n", "python"},
            {"tool_sh", "#!/bin/bash\necho 1\n", "bash"},
            {"tool_rb", "#!/usr/bin/env ruby\nputs 1\n", "ruby"},
            {"tool_pl", "#!/usr/bin/perl\nprint 1;\n", "perl"},
            {"tool_js", "#!/usr/bin/env node\nconsole.log(1)\n", "javascript"},
            {"tool_lua", "#!/usr/bin/env lua\nprint(1)\n", "lua"},
            {"tool_php", "#!/usr/bin/env php\n<?php echo 1;\n", "php"},
            {"tool_pwsh", "#!/usr/bin/env pwsh\nWrite-Output 1\n", "powershell"},
            // Modeline Vim / Emacs
            {"note_vim", "# vim: set ft=python:\nx = 1\n", "python"},
            {"note_vi", "// vi: filetype=rust\nfn main() {}\n", "rust"},
            {"note_emacs", "# -*- mode: ruby -*-\nputs 1\n", "ruby"},
        };

        for (const Case &c : cases) {
            const QString got = LanguageDetector::detectForFile(QString::fromUtf8(c.fileName), QByteArray(c.content));
            QVERIFY2(got == QLatin1String(c.expectedId),
                     qPrintable(QString("File %1: atteso %2, ottenuto %3")
                                    .arg(QString::fromUtf8(c.fileName), QString::fromUtf8(c.expectedId), got)));
        }

        // .h in progetto C vs C++
        QTemporaryDir dirC, dirCpp;
        writeFile(dirC.path() + "/util.c", "int f(void) { return 0; }\n");
        writeFile(dirC.path() + "/util.h", "int f(void);\n");
        QCOMPARE(LanguageDetector::detectForFile(dirC.path() + "/util.h", "int f(void);\n", dirC.path()),
                 QString("c"));

        writeFile(dirCpp.path() + "/widget.cpp", "int main() { return 0; }\n");
        writeFile(dirCpp.path() + "/widget.h", "int g(void);\n");
        QCOMPARE(LanguageDetector::detectForFile(dirCpp.path() + "/widget.h", "int g(void);\n", dirCpp.path()),
                 QString("cpp"));
        QCOMPARE(LanguageDetector::detectForFile(dirC.path() + "/cls.h", "class Foo { public: int x; };\n", dirC.path()),
                 QString("cpp"));

        // Proposta discreta per foglio senza nome senza cambiare linguaggio se l'utente l'ha scelto
        QCOMPARE(LanguageDetector::proposeFromContent("#!/usr/bin/env python3\nprint(1)\n").languageId, QString("python"));
        QCOMPARE(LanguageDetector::proposeFromContent("fn main() {\n    println!(\"hi\");\n}\n").languageId, QString("rust"));
        QCOMPARE(LanguageDetector::proposeFromContent("\\documentclass{article}\n\\begin{document}\n").languageId, QString("latex"));
        QCOMPARE(LanguageDetector::proposeFromContent("public class A {\n    public static void main(String[] a) {}\n}\n").languageId, QString("java"));

        MainWindow win;
        win.newUntitledTab("text");
        win.editor()->setText("fn main() {\n    println!(\"ok\");\n}\n");
        QTest::qWait(50);
        // Non cambia automaticamente la modalità (resta text), ma propone discretamente Rust!
        QCOMPARE(win.activeTab()->languageId, QString("text"));
        QCOMPARE(win.activeTab()->proposedLanguageId, QString("rust"));
        // Se l'utente sceglie esplicitamente C, non propone né cambia più!
        win.setActiveTabLanguage("c");
        win.editor()->setText("fn main() {\n    println!(\"ok\");\n}\n");
        QTest::qWait(50);
        QCOMPARE(win.activeTab()->languageId, QString("c"));
        QVERIFY(win.activeTab()->proposedLanguageId.isEmpty());
    }

    // ------------------------------------------------------------------ 2. Evidenziazione token per ogni linguaggio (tabella)
    void syntaxHighlightingTable()
    {
        struct Case {
            const char *langId;
            const char *sample;
            int minDistinctStyles;
        };
        const QList<Case> cases{
            {"c", "#include <stdio.h>\n// commento\nint main(void) { return 42; }\n", 3},
            {"cpp", "// c++\nclass A { constexpr int f() { return 7; } };\n", 3},
            {"rust", "// rs\n#[derive(Debug)]\nfn main() { let x: i32 = 42; println!(\"hi\"); }\n", 4},
            {"go", "// go\npackage main\nfunc main() { var x int = 10; println(`raw`) }\n", 4},
            {"python", "@decoratore\ndef f(x: int):\n    \"\"\"doc\n    riga2\"\"\"\n    return f\"val={x}\"\n", 4},
            {"latex", "% commento\n\\section{Titolo} $a+b$\n", 3},
            {"java", "// java\n@Override\npublic class A { public static void main(String[] a) { int n = 5; System.out.println(\"hi\"); } }\n", 4},
            {"kotlin", "// kt\nfun main() { val x: Int = 10; println(\"ok\") }\n", 4},
            {"csharp", "// cs\npublic class P { static void Main() { string s = \"ok\"; int n = 3; } }\n", 4},
            {"php", "<?php\n// commento\nfunction f($x) { return \"ok\" . 1; }\n", 4},
            {"lua", "-- commento\nlocal function f(x)\n    return \"hi\" .. 1\nend\n", 4},
            {"perl", "# perl\nmy $x = 42;\nsub f { print \"ok\"; }\n", 4},
            {"r", "# R\nf <- function(x) { return(x + 1) }\n", 3},
            {"swift", "// swift\nfunc main() { let s: String = \"ok\"; let n = 1 }\n", 4},
            {"dart", "// dart\nvoid main() { final String s = 'ok'; print(42); }\n", 4},
            {"scala", "// scala\nobject Main { def f(x: Int) = \"ok\" }\n", 4},
            {"haskell", "-- hs\nmain :: IO ()\nmain = putStrLn \"ok\"\n", 3},
            {"assembly", "; asm\n.global main\nmain:\n    mov %eax, 42\n    ret\n", 4},
            {"toml", "# toml\n[package]\nname = \"lesto\"\nport = 8080\n", 4},
            {"ini", "# ini\n[section]\nkey = true\n", 3},
            {"makefile", "# mk\nall:\n\t$(CC) main.c\n", 3},
            {"dockerfile", "# docker\nFROM ubuntu:24.04\nRUN echo \"$HOME\"\n", 3},
            {"powershell", "<# blocco #>\nfunction Test-Ok { $x = \"ciao\"; return 1 }\n", 4},
            {"javascript", "// js\nconst f = () => { return \"hi\" + 1; };\n", 3},
            {"typescript", "// ts\ninterface Utente { readonly nome: string; }\nconst n: number = 1;\n", 4},
            {"bash", "# sh\nif [ -f \"$x\" ]; then echo 1; fi\n", 3},
            {"ruby", "# rb\ndef saluta(nome)\n  puts \"ciao\"\nend\n", 3},
            {"sql", "-- sql\nSELECT id, name FROM users WHERE age > 18;\n", 3},
            {"cmake", "# cmake\nproject(Lesto)\nset(VAR \"val\")\n", 3},
            {"json", "{\"chiave\": 123, \"ok\": true}\n", 3},
            {"yaml", "# yaml\nname: Lesto\ncount: 3\n", 3},
            {"markdown", "# Titolo\nTesto con `codice`\n", 2},
            {"html", "<!-- c --><div class=\"a\">ok</div>\n", 3},
            {"css", "/* c */ body { color: #fff; margin: 4px; }\n", 3},
            {"xml", "<!-- c --><root attr=\"1\"/>\n", 3},
        };

        LatexEditor ed;
        for (const Case &c : cases) {
            ed.setLanguage(QString::fromUtf8(c.langId));
            ed.setText(QString::fromUtf8(c.sample));
            const int styles = distinctNonZeroStyles(ed);
            QVERIFY2(styles >= c.minDistinctStyles,
                     qPrintable(QString("Linguaggio %1: solo %2 stili distinti (attesi >= %3)")
                                    .arg(QString::fromUtf8(c.langId)).arg(styles).arg(c.minDistinctStyles)));
        }

        // Casi speciali richiesti esplicitamente:
        // 1) Commenti annidati Rust: /* esterno /* interno */ ancora_commento */ let ok = 1;
        ed.setLanguage("rust");
        ed.setText("/* esterno\n/* interno */\nancora_commento */\nlet ok = r#\"riga1\nriga2\"#;\n");
        QCOMPARE(styleAtSubstring(ed, "ancora_commento"), int(GenericCodeLexer::Comment));
        QCOMPARE(styleAtSubstring(ed, "let"), int(GenericCodeLexer::Keyword));
        QCOMPARE(styleAtSubstring(ed, "riga2"), int(GenericCodeLexer::String));

        // 2) Python: decoratore, f-string e stringa multiriga
        ed.setLanguage("python");
        ed.setText("@mio_dec\ndef f(x):\n    s = f\"ciao {x}\"\n    m = \"\"\"uno\ndue\"\"\"\n");
        QCOMPARE(styleAtSubstring(ed, "@mio_dec"), int(QsciLexerPython::Decorator));
        QCOMPARE(styleAtSubstring(ed, "f\"ciao"), int(QsciLexerPython::DoubleQuotedFString));
        QCOMPARE(styleAtSubstring(ed, "due"), int(QsciLexerPython::TripleDoubleQuotedString));

        // 3) Haskell commenti annidati {- {- -} ancora -}
        ed.setLanguage("haskell");
        ed.setText("{- uno {- due -}\nancora -}\nmodule Main where\n");
        QCOMPARE(styleAtSubstring(ed, "ancora"), int(GenericCodeLexer::Comment));
        QCOMPARE(styleAtSubstring(ed, "module"), int(GenericCodeLexer::Keyword));

        // 4) Go stringa multiriga backtick
        ed.setLanguage("go");
        ed.setText("package main\nvar s = `prima\nseconda`\nfunc main() {}\n");
        QCOMPARE(styleAtSubstring(ed, "seconda"), int(GenericCodeLexer::String));
        QCOMPARE(styleAtSubstring(ed, "func"), int(GenericCodeLexer::Keyword));
    }

    // ------------------------------------------------------------------ 3. Indentazione automatica & rientro (tabella)
    void autoIndentAndDedentTable()
    {
        struct Case {
            const char *langId;
            const char *openerLine;
            const char *expectedIndent;
            const char *closerTyping;
            const char *expectedCloserLine;
        };
        const QList<Case> cases{
            {"c", "int main(void) {", "    ", "}", "}"},
            {"cpp", "class A {", "    ", "}", "}"},
            {"rust", "fn main() {", "    ", "}", "}"},
            {"go", "func main() {", "\t", "}", "}"},
            {"java", "public class A {", "    ", "}", "}"},
            {"kotlin", "fun main() {", "    ", "}", "}"},
            {"csharp", "class P {", "    ", "}", "}"},
            {"php", "function f() {", "    ", "}", "}"},
            {"perl", "sub f {", "    ", "}", "}"},
            {"r", "f <- function(x) {", "  ", "}", "}"},
            {"swift", "func main() {", "    ", "}", "}"},
            {"dart", "void main() {", "  ", "}", "}"},
            {"scala", "object Main {", "  ", "}", "}"},
            {"powershell", "function f {", "    ", "}", "}"},
            {"javascript", "function f() {", "  ", "}", "}"},
            {"typescript", "interface A {", "  ", "}", "}"},
            {"css", "body {", "  ", "}", "}"},
            {"json", "{", "  ", "}", "}"},
            {"python", "def f(x):", "    ", "else:", "else:"},
            {"yaml", "services:", "  ", "", ""},
            {"bash", "if true; then", "    ", "fi", "fi"},
            {"bash", "for x in 1 2; do", "    ", "done", "done"},
            {"ruby", "def saluta", "  ", "end", "end"},
            {"ruby", "items.each do |x|", "  ", "end", "end"},
            {"ruby", "class Persona", "  ", "end", "end"},
            {"lua", "if x then", "    ", "end", "end"},
            {"latex", "\\begin{itemize}", "  ", "\\end{itemize}", "\\end{itemize}"},
            {"html", "<div>", "  ", "</div>", "</div>"},
            {"xml", "<root>", "  ", "</root>", "</root>"},
            {"makefile", "all:", "\t", "", ""},
        };

        LatexEditor ed;
        ed.resize(600, 300);
        ed.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ed));
        ed.setAutoCloseEnabled(false); // testa indentazione pura e rientro esplicito

        for (const Case &c : cases) {
            ed.setLanguage(QString::fromUtf8(c.langId));
            ed.setText(QString::fromUtf8(c.openerLine));
            ed.setCursorPosition(0, int(qstrlen(c.openerLine)));
            QTest::keyClick(&ed, Qt::Key_Return);
            QString line1 = ed.text(1);
            while (line1.endsWith('\n') || line1.endsWith('\r')) line1.chop(1);
            QVERIFY2(line1 == QString::fromUtf8(c.expectedIndent),
                     qPrintable(QString("Lang %1 dopo '%2'+Invio: atteso '%3', ottenuto '%4'")
                                    .arg(c.langId, c.openerLine, c.expectedIndent, line1)));

            if (qstrlen(c.closerTyping) > 0) {
                const QString ct = QString::fromUtf8(c.closerTyping);
                QTest::keyClicks(&ed, ct);
                // N11: parole chiave identificatore (fi, done, end) si confermano a parola completa con Esc + Invio
                const QChar lastCh = ct.at(ct.size() - 1);
                if (lastCh.isLetterOrNumber() || lastCh == '_') {
                    QTest::keyClick(&ed, Qt::Key_Escape); // chiude eventuale popup suggerimenti (es. "find")
                    QTest::keyClick(&ed, Qt::Key_Return);
                }
                QString afterClose = ed.text(1);
                while (afterClose.endsWith('\n') || afterClose.endsWith('\r')) afterClose.chop(1);
                QVERIFY2(afterClose == QString::fromUtf8(c.expectedCloserLine),
                         qPrintable(QString("Lang %1 dopo rientro '%2': atteso '%3', ottenuto '%4'")
                                        .arg(c.langId, c.closerTyping, c.expectedCloserLine, afterClose)));
            }
        }

        // Python: rientro automatico dopo return / break / pass
        ed.setLanguage("python");
        ed.setText("def f(x):\n    if x:\n        return 1");
        ed.setCursorPosition(2, 16);
        QTest::keyClick(&ed, Qt::Key_Return);
        QCOMPARE(ed.text(3), QString("    "));

        // Ignora parentesi dentro stringhe e commenti!
        ed.setLanguage("c");
        ed.setText("printf(\"{\"); // (");
        ed.setCursorPosition(0, 17);
        QTest::keyClick(&ed, Qt::Key_Return);
        QCOMPARE(ed.text(1), QString(""));

        // Invio tra { e } apre il blocco su 3 righe con 1 solo annullamento!
        ed.setLanguage("rust");
        ed.setText("fn main() {}");
        ed.setCursorPosition(0, 11); // tra { e }
        QTest::keyClick(&ed, Qt::Key_Return);
        QCOMPARE(ed.text(), QString("fn main() {\n    \n}"));
        int ln = 0, col = 0;
        ed.getCursorPosition(&ln, &col);
        QCOMPARE(ln, 1);
        QCOMPARE(col, 4);
        ed.undo();
        QCOMPARE(ed.text(), QString("fn main() {}"));

        // Rispetta .editorconfig e indentazione già presente nel file
        QTemporaryDir ecDir;
        writeFile(ecDir.path() + "/.editorconfig", "root = true\n[*.rs]\nindent_style = tab\nindent_size = 2\n");
        const QString rsPath = ecDir.path() + "/demo.rs";
        writeFile(rsPath, "fn main() {}\n");
        const IndentStyle ecStyle = LanguageDetector::detectIndentStyle(
            rsPath, "fn main() {}\n", LanguageRegistry::instance().findById("rust"));
        QVERIFY(ecStyle.fromEditorConfig);
        QVERIFY(ecStyle.useTabs);
        QCOMPARE(ecStyle.tabWidth, 2);

        const IndentStyle twoSpaceStyle = LanguageDetector::detectIndentStyle(
            "", "fn main() {\n  let a = 1;\n  if a > 0 {\n    let b = 2;\n  }\n}\n",
            LanguageRegistry::instance().findById("rust"));
        QVERIFY(twoSpaceStyle.fromFileContent);
        QVERIFY(!twoSpaceStyle.useTabs);
        QCOMPARE(twoSpaceStyle.tabWidth, 2);

        // Tab / Shift+Tab su selezione multiriga (1 solo annullamento)
        ed.setLanguage("rust");
        ed.setText("let a = 1;\nlet b = 2;");
        ed.setSelection(0, 0, 1, 10);
        QTest::keyClick(&ed, Qt::Key_Tab);
        QCOMPARE(ed.text(), QString("    let a = 1;\n    let b = 2;"));
        QTest::keyClick(&ed, Qt::Key_Backtab);
        QCOMPARE(ed.text(), QString("let a = 1;\nlet b = 2;"));
        ed.undo();
        QCOMPARE(ed.text(), QString("    let a = 1;\n    let b = 2;"));

        // Incollare non deve deformare il testo!
        ed.setAutoCloseEnabled(true);
        ed.setLanguage("python");
        ed.setText("");
        const QString pasted = "def f():\n    if True:\n        return 1\n    else:\n        return 2\n";
        QApplication::clipboard()->setText(pasted);
        ed.paste();
        QCOMPARE(ed.text(), pasted);
    }

    // ------------------------------------------------------------------ 4. Chiusura automatica + Ctrl+/
    void autoCloseAndToggleComment()
    {
        LatexEditor ed;
        ed.resize(600, 300);
        ed.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ed));
        ed.setLanguage("rust");
        ed.setAutoCloseEnabled(true);

        // Chiusura automatica e scavalcamento chiusura già presente
        ed.setText("");
        QTest::keyClicks(&ed, "fn f(");
        QCOMPARE(ed.text(), QString("fn f()"));
        QTest::keyClicks(&ed, "x");
        QCOMPARE(ed.text(), QString("fn f(x)"));
        QTest::keyClicks(&ed, ")"); // scavalca la ')' già presente
        QCOMPARE(ed.text(), QString("fn f(x)"));

        // Avvolgimento selezione con virgolette e parentesi
        ed.setText("ciao");
        ed.setSelection(0, 0, 0, 4);
        QTest::keyClicks(&ed, "\"");
        QCOMPARE(ed.text(), QString("\"ciao\""));

        // Backspace tra coppia vuota elimina entrambi in 1 undo
        ed.setText("");
        QTest::keyClicks(&ed, "[");
        QCOMPARE(ed.text(), QString("[]"));
        QTest::keyClick(&ed, Qt::Key_Backspace);
        QCOMPARE(ed.text(), QString(""));
        ed.undo();
        QCOMPARE(ed.text(), QString("[]"));

        // Simulazione sequenza e.sh con auto-close ATTIVO: nessuno '}' duplicato!
        ed.setText("");
        QTest::keyClicks(&ed, "fn main() {");
        QTest::keyClick(&ed, Qt::Key_Return);
        QTest::keyClicks(&ed, "let x = 1;");
        QTest::keyClick(&ed, Qt::Key_Return);
        QTest::keyClicks(&ed, "}");
        QCOMPARE(ed.text(), QString("fn main() {\n    let x = 1;\n}"));

        // Disattivazione chiusura automatica
        ed.setAutoCloseEnabled(false);
        ed.setText("");
        QTest::keyClicks(&ed, "(");
        QCOMPARE(ed.text(), QString("("));

        // Ctrl+/ commenta e scommenta in vari linguaggi (1 solo annullamento)
        ed.setLanguage("c");
        ed.setText("int a = 1;\nint b = 2;");
        ed.setSelection(0, 0, 1, 10);
        QTest::keyClick(&ed, Qt::Key_Slash, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString("// int a = 1;\n// int b = 2;"));
        QTest::keyClick(&ed, Qt::Key_Slash, Qt::ControlModifier);
        QCOMPARE(ed.text(), QString("int a = 1;\nint b = 2;"));
        ed.undo();
        QCOMPARE(ed.text(), QString("// int a = 1;\n// int b = 2;"));

        ed.setLanguage("python");
        ed.setText("    x = 1\n    y = 2");
        ed.setSelection(0, 0, 1, 9);
        ed.toggleComment();
        QCOMPARE(ed.text(), QString("    # x = 1\n    # y = 2"));
        ed.toggleComment();
        QCOMPARE(ed.text(), QString("    x = 1\n    y = 2"));

        ed.setLanguage("html");
        ed.setText("<div>ciao</div>");
        ed.setCursorPosition(0, 0);
        ed.toggleComment();
        QCOMPARE(ed.text(), QString("<!-- <div>ciao</div> -->"));
        ed.toggleComment();
        QCOMPARE(ed.text(), QString("<div>ciao</div>"));
    }

    // ------------------------------------------------------------------ 5. Regressione l2.sh: niente doppio rientro dopo return/break/continue/raise/pass
    void noDoubleDedentSequencesTable()
    {
        struct SeqCase {
            const char *name;
            const char *langId;
            QStringList typedLines;
            QString expectedText;
        };
        const QList<SeqCase> cases{
            {"py_return_else", "python",
             {"def f(x):", "if x:", "return {\"a\": 1}", "else:", "pass"},
             "def f(x):\n    if x:\n        return {\"a\": 1}\n    else:\n        pass"},
            {"py_break_else", "python",
             {"def f(xs):", "for x in xs:", "if x:", "break", "else:", "pass"},
             "def f(xs):\n    for x in xs:\n        if x:\n            break\n        else:\n            pass"},
            {"py_continue_elif", "python",
             {"def f(xs):", "for x in xs:", "if x == 1:", "continue", "elif x == 2:", "pass"},
             "def f(xs):\n    for x in xs:\n        if x == 1:\n            continue\n        elif x == 2:\n            pass"},
            {"py_raise_except_finally", "python",
             {"def f():", "try:", "raise ValueError()", "except ValueError:", "pass", "finally:", "pass"},
             "def f():\n    try:\n        raise ValueError()\n    except ValueError:\n        pass\n    finally:\n        pass"},
            {"py_pass_else", "python",
             {"def f(x):", "if x:", "pass", "else:", "pass"},
             "def f(x):\n    if x:\n        pass\n    else:\n        pass"},
            {"py_nested_if_return_else", "python",
             {"def f(a, b):", "if a:", "if b:", "return 1", "else:", "return 2"},
             "def f(a, b):\n    if a:\n        if b:\n            return 1\n        else:\n            return 2"},
            {"sh_if_else_fi", "bash",
             {"if true; then", "echo \"ciao\"", "else", "echo \"no\"", "fi"},
             "if true; then\n    echo \"ciao\"\nelse\n    echo \"no\"\nfi"},
            {"sh_for_break_done", "bash",
             {"for i in 1 2; do", "break", "done"},
             "for i in 1 2; do\n    break\ndone"},
            {"rb_def_if_return_else_end", "ruby",
             {"def f(x)", "if x", "return 1", "else", "2", "end", "end"},
             "def f(x)\n  if x\n    return 1\n  else\n    2\n  end\nend"},
            {"lua_func_if_return_else_end", "lua",
             {"function f(x)", "if x then", "return 1", "else", "return 2", "end", "end"},
             "function f(x)\n    if x then\n        return 1\n    else\n        return 2\n    end\nend"},
            {"js_template_literal_return", "javascript",
             {"function f() {", "return `a${1}`;", "}"},
             "function f() {\n  return `a${1}`;\n}"},
        };

        LatexEditor ed;
        ed.resize(600, 300);
        ed.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ed));
        ed.setAutoCloseEnabled(true);

        for (const SeqCase &c : cases) {
            ed.setLanguage(QString::fromUtf8(c.langId));
            ed.setText("");
            const LanguageProfile *prof = LanguageRegistry::instance().findById(QString::fromUtf8(c.langId));
            for (int i = 0; i < c.typedLines.size(); ++i) {
                const QString &ln = c.typedLines.at(i);
                QTest::keyClicks(&ed, ln);
                QTest::keyClick(&ed, Qt::Key_Escape); // chiude eventuale popup
                if (i + 1 < c.typedLines.size()) {
                    QTest::keyClick(&ed, Qt::Key_Return);
                } else if (prof && prof->indent.decreaseOnKeywords.contains(ln.trimmed())) {
                    // N11: conferma la parola chiave di chiusura finale con Invio
                    QTest::keyClick(&ed, Qt::Key_Return);
                }
            }
            QString actual = ed.text();
            while ((actual.endsWith('\n') || actual.endsWith(' ') || actual.endsWith('\t')) &&
                   !c.expectedText.endsWith(actual.back()))
                actual.chop(1);
            QVERIFY2(actual == c.expectedText,
                     qPrintable(QString("Caso %1 (%2):\nATTESO:\n%3\nOTTENUTO:\n%4")
                                    .arg(c.name, c.langId, c.expectedText, actual)));
        }
    }

    // N11 (c4.sh): Parole che iniziano con una keyword di rientro (find, done_x, endpoint, elsewhere,
    // rescue_me, when_ready, until_done) NON devono MAI dedentare né durante la digitazione né dopo Invio!
    void n11_c4_wholeWordKeywordDedentOnly()
    {
        struct PrefixCase {
            const char *name;
            const char *langId;
            QStringList typedLines;
            QString expectedText;
        };
        const QVector<PrefixCase> cases{
            {"sh_find_and_done_x", "bash",
             {"if true; then", "find .", "done_x=1", "fi"},
             "if true; then\n    find .\n    done_x=1\nfi"},
            {"sh_elsewhere_in_if", "bash",
             {"if true; then", "elsewhere=1", "elif_var=2", "fi"},
             "if true; then\n    elsewhere=1\n    elif_var=2\nfi"},
            {"py_elsewhere_and_exceptional", "python",
             {"def f():", "if True:", "elsewhere = 1", "exceptional = 2", "else:", "pass"},
             "def f():\n    if True:\n        elsewhere = 1\n        exceptional = 2\n    else:\n        pass"},
            {"rb_endpoint_rescue_when", "ruby",
             {"def f", "endpoint = 1", "rescue_me = 2", "when_ready = 3", "end"},
             "def f\n  endpoint = 1\n  rescue_me = 2\n  when_ready = 3\nend"},
            {"lua_endpoint_until_done", "lua",
             {"if x then", "endpoint = 1", "until_done = 2", "end"},
             "if x then\n    endpoint = 1\n    until_done = 2\nend"},
        };

        LatexEditor ed;
        ed.resize(600, 300);
        ed.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ed));
        ed.setAutoCloseEnabled(false);

        for (const PrefixCase &c : cases) {
            ed.setLanguage(QString::fromUtf8(c.langId));
            ed.setText("");
            for (int i = 0; i < c.typedLines.size(); ++i) {
                const QString &ln = c.typedLines.at(i);
                for (int k = 0; k < ln.size(); ++k) {
                    QTest::keyClicks(&ed, ln.mid(k, 1));
                    // Verifica durante la digitazione stessa: su "find ." dopo "fi" non deve saltare a colonna 0!
                    if (ln.startsWith(QLatin1String("find ")) && k == 1) {
                        QVERIFY2(ed.text(i).startsWith(QLatin1String("    fi")),
                                 qPrintable("Salto prematuro a colonna 0 scrivendo 'find': " + ed.text(i)));
                    }
                }
                QTest::keyClick(&ed, Qt::Key_Escape);
                QTest::keyClick(&ed, Qt::Key_Return);
            }
            QString actual = ed.text();
            while (actual.endsWith('\n') || actual.endsWith(' ') || actual.endsWith('\t'))
                actual.chop(1);
            QVERIFY2(actual == c.expectedText,
                     qPrintable(QString("Caso N11 %1:\nATTESO:\n%2\nOTTENUTO:\n%3")
                                    .arg(c.name, c.expectedText, actual)));
        }
    }

    // N12: .editorconfig deve essere indipendente dall'ordine di indent_size=tab e tab_width=8!
    void n12_editorConfigOrderIndependentTabWidth()
    {
        QTemporaryDir d1, d2;
        auto writeF = [](const QString &p, const QByteArray &b) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(b);
        };
        writeF(d1.path() + "/.editorconfig", "root = true\n[*]\nindent_style = tab\nindent_size = tab\ntab_width = 8\n");
        writeF(d1.path() + "/a.c", "int x;\n");

        writeF(d2.path() + "/.editorconfig", "root = true\n[*]\nindent_style = tab\ntab_width = 8\nindent_size = tab\n");
        writeF(d2.path() + "/a.c", "int x;\n");

        IndentStyle s1, s2;
        QVERIFY(LanguageDetector::parseEditorConfigForFile(d1.path() + "/a.c", s1));
        QVERIFY(LanguageDetector::parseEditorConfigForFile(d2.path() + "/a.c", s2));
        QVERIFY(s1.useTabs && s2.useTabs);
        QCOMPARE(s1.tabWidth, 8);
        QCOMPARE(s2.tabWidth, 8);
    }

    // N13: Rust char literal Unicode ('è', '€', '\u{00E8}') deve essere stile String, lifetime 'a stile Attribute!
    void n13_rustUnicodeCharLiteralVsLifetime()
    {
        LatexEditor ed;
        ed.resize(600, 200);
        ed.setLanguage(QStringLiteral("rust"));
        const QString code = QString::fromUtf8("fn f<'a>(s: &'a str) { let c = 'è'; let e = '€'; let u = '\\u{00E8}'; }\n");
        ed.setText(code);
        const QByteArray raw = code.toUtf8();
        ed.SendScintilla(QsciScintillaBase::SCI_COLOURISE, 0, raw.size());

        const int posLifetime = raw.indexOf("'a");
        const int posEgrave = raw.indexOf("'è'");
        const int posEuro = raw.indexOf("'€'");
        const int posUnicodeEsc = raw.indexOf("'\\u{00E8}'");
        QVERIFY(posLifetime >= 0 && posEgrave >= 0 && posEuro >= 0 && posUnicodeEsc >= 0);

        auto styleAt = [&](int bytePos) {
            return int(ed.SendScintilla(QsciScintillaBase::SCI_GETSTYLEAT, bytePos));
        };
        QCOMPARE(styleAt(posLifetime), int(GenericCodeLexer::Attribute));
        QCOMPARE(styleAt(posEgrave), int(GenericCodeLexer::String));
        QCOMPARE(styleAt(posEgrave + 3), int(GenericCodeLexer::String)); // apostrofo di chiusura dopo 2 byte di 'è'
        QCOMPARE(styleAt(posEuro), int(GenericCodeLexer::String));
        QCOMPARE(styleAt(posUnicodeEsc), int(GenericCodeLexer::String));
    }

    // N6: Il worker di rilevamento usa un'istantanea immutabile O(1) dei profili mentre la GUI ricarica i profili!
    void n6_concurrentProfileSnapshotRaceFree()
    {
        std::atomic<bool> stop{false};
        std::atomic<int> detections{0};
        QVector<QFuture<void>> workers;
        for (int t = 0; t < 4; ++t) {
            workers.push_back(QtConcurrent::run([&] {
                while (!stop.load(std::memory_order_relaxed)) {
                    const auto snap = LanguageRegistry::instance().snapshotProfiles();
                    if (snap) {
                        const QString id = LanguageDetector::detectForFile(
                            QStringLiteral("/tmp/test.rs"), QByteArray("fn main() {}\n"), {}, *snap);
                        if (id == QLatin1String("rust"))
                            detections.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }));
        }
        // Le ricariche continuano finché i lavoratori non hanno davvero rilevato in parallelo:
        // altrimenti, su una macchina veloce, le 40 ricariche possono finire prima che i thread partano.
        QElapsedTimer guard;
        guard.start();
        for (int i = 0; (i < 40 || detections.load() < 200) && guard.elapsed() < 10000; ++i)
            LanguageRegistry::instance().reloadUserProfiles();
        stop.store(true, std::memory_order_relaxed);
        for (auto &f : workers)
            f.waitForFinished();
        QVERIFY(detections.load() > 0);
    }
};

QTEST_MAIN(LanguageIndentTests)
#include "language_indent_tests.moc"
