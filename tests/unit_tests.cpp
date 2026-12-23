#include "CompletionIndex.h"
#include "DiffView.h"
#include "FileExplorer.h"
#include "GitClient.h"
#include "LanguageProfile.h"
#include "LatexContext.h"
#include "LogParser.h"
#include "LspClient.h"
#include "ProjectMirror.h"
#include "QuickOpenDialog.h"
#include "RunController.h"
#include "TerminalWidget.h"
#include "ThemeManager.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using LatexContext::Kind;

class UnitTests : public QObject {
    Q_OBJECT
private slots:
    void detectCommand()
    {
        auto c = LatexContext::detect("Sia \\fra");
        QCOMPARE(c.kind, Kind::Command);
        QCOMPARE(c.prefix, QString("\\fra"));
        QCOMPARE(LatexContext::detect("a capo \\\\fr").kind, Kind::None);
        QCOMPARE(LatexContext::detect("\\f").kind, Kind::None);
    }
    void detectArguments()
    {
        auto r = LatexContext::detect("vedi \\ref{lem:");
        QCOMPARE(r.kind, Kind::Label);
        QCOMPARE(r.prefix, QString("lem:"));
        auto c = LatexContext::detect("\\cite{a,hop");
        QCOMPARE(c.kind, Kind::Citation);
        QCOMPARE(c.prefix, QString("hop"));
        auto e = LatexContext::detect("  \\begin{ite");
        QCOMPARE(e.kind, Kind::Environment);
        QCOMPARE(e.prefix, QString("ite"));
        QCOMPARE(LatexContext::detect("\\ref{x} e poi").kind, Kind::None);
    }
    void mathMode()
    {
        QVERIFY(LatexContext::isMathMode("testo $x + "));
        QVERIFY(!LatexContext::isMathMode("testo $x$ e "));
        QVERIFY(LatexContext::isMathMode("\\[ a = "));
        QVERIFY(!LatexContext::isMathMode("\\[ a \\] dopo "));
        QVERIFY(LatexContext::isMathMode("\\begin{align}\n x &= "));
        QVERIFY(!LatexContext::isMathMode("\\begin{align} x \\end{align} "));
        QVERIFY(!LatexContext::isMathMode("$a \\text{se "));
        QVERIFY(LatexContext::isMathMode("$a \\text{se} b"));
        QVERIFY(!LatexContext::isMathMode("costa 5\\$ e "));
        QVERIFY(!LatexContext::isMathMode("% $ commento\n testo "));
    }
    void engine()
    {
        QCOMPARE(LatexContext::detectEngine("\\documentclass{article}"), QString("pdflatex"));
        QCOMPARE(LatexContext::detectEngine("% !TEX program = lualatex\n\\documentclass{article}"), QString("lualatex"));
        QCOMPARE(LatexContext::detectEngine("\\usepackage{fontspec}"), QString("xelatex"));
        QCOMPARE(LatexContext::detectEngine("% \\usepackage{fontspec}"), QString("pdflatex"));
    }
    void labelsAndBib()
    {
        QCOMPARE(LatexContext::labels("\\label{a} x \\label{b}\\label{a}"), QStringList({"a", "b"}));
        QCOMPARE(LatexContext::bibliographyFiles("\\bibliography{rif,altro}\n\\addbibresource{x.bib}"),
                 QStringList({"rif.bib", "altro.bib", "x.bib"}));
        QCOMPARE(LatexContext::bibKeys("@book{k1,\n title={a}}\n@comment{x,}\n@Article{ k2 ,"), QStringList({"k1", "k2"}));
    }
    void ranking()
    {
        const auto &idx = CompletionIndex::instance();
        QVERIFY(idx.size() > 150);
        QCOMPARE(idx.commands("\\fra", true).front()->trigger, QString("\\frac"));
        QCOMPARE(idx.commands("\\beg", false).front()->trigger, QString("\\begin"));
        QCOMPARE(idx.commands("\\cit", false).front()->trigger, QString("\\cite"));
        QCOMPARE(idx.commands("\\sum", true).front()->trigger, QString("\\sum"));
        QCOMPARE(idx.environments("ite").front()->trigger, QString("itemize"));
        auto t = idx.commands("\\te", false);
        QVERIFY(!t.front()->mathOnly);
    }
    void snippetExpansion()
    {
        auto ex = expandSnippet("\\frac{$1}{$2}$0", "");
        QCOMPARE(ex.text, QString("\\frac{}{}"));
        QCOMPARE(int(ex.fields.size()), 3);
        QCOMPARE(ex.fields[0].start, 6);
        QCOMPARE(ex.fields[1].start, 8);
        QCOMPARE(ex.fields[2].start, 9);
        auto env = expandSnippet("\\begin{$1}\n\t$0\n\\end{$1}", "  ");
        QCOMPARE(env.text, QString("\\begin{}\n    \n  \\end{}"));
        QCOMPARE(env.fields[0].number, 1);
        QCOMPARE(env.fields[2].number, 1);
        QCOMPARE(expandSnippet("costo $$5", "").text, QString("costo $5"));
    }
    void logParser()
    {
        const QString log = "(./main.tex\n"
                            "./main.tex:12: Undefined control sequence.\n"
                            "l.12 \\fooo\n"
                            "! Emergency stop.\n"
                            "LaTeX Warning: Reference `x' on page 1 undefined on input line 7.\n";
        LogSummary s = LogParser::parse(log);
        QCOMPARE(s.errors.size(), 1);
        QCOMPARE(s.errors.first().file, QString("main.tex"));
        QCOMPARE(s.errors.first().line, 12);
        QVERIFY(s.undefinedReferences);
        QCOMPARE(s.warnings.first().line, 7);

        LogSummary b = LogParser::parse("! Missing $ inserted.\n<inserted text>\n$\nl.9 a^\n");
        QCOMPARE(b.errors.first().line, 9);

        const QString runaway = "Runaway argument?\n{2$. \\par \\section {Dimostrazione}\\ETC.\n"
                                "! File ended while scanning use of \\frac .\n<*> main.tex\n";
        LogSummary c = LogParser::parse(runaway, "riga uno\n$\\frac{1}{2$.\n\n\\section{Dimostrazione}\n");
        QCOMPARE(c.errors.first().line, 2);
    }
    void mirrorOfHugeWorkspaceKeepsDocumentFolder()
    {
        QTemporaryDir proj, cache;
        const auto put = [&](const QString &rel) {
            QDir().mkpath(QFileInfo(proj.filePath(rel)).absolutePath());
            QFile f(proj.filePath(rel));
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write("x") == 1);
        };
        for (int i = 0; i <= ProjectMirror::kMaxFiles; ++i)
            put(QStringLiteral("dati/f%1.txt").arg(i));
        put("tesi/main.tex");
        put("tesi/parti/uno.tex");
        const QString out = cache.path() + "/src";
        ProjectMirror m(proj.path(), out);
        auto st = m.sync({}, "tesi");
        QVERIFY(st.truncated && !st.error.isEmpty());
        QVERIFY(QFileInfo::exists(out + "/tesi/main.tex") && QFileInfo::exists(out + "/tesi/parti/uno.tex"));
        QVERIFY(!QFileInfo::exists(out + "/dati"));
        QVERIFY(m.directories().contains("tesi/parti"));
        // Le compilazioni successive guardano solo la cartella del documento e vedono i file nuovi.
        put("tesi/parti/due.tex");
        st = m.sync({}, "tesi");
        QCOMPARE(st.scanned, 3);
        QVERIFY(QFileInfo::exists(out + "/tesi/parti/due.tex"));
    }

    void mirror()
    {
        QTemporaryDir proj, cache;
        QDir(proj.path()).mkpath("cap");
        QDir(proj.path()).mkpath(".git");
        auto write = [&](const QString &rel, const QByteArray &data) {
            QFile f(proj.path() + '/' + rel);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(data);
        };
        write("main.tex", "disco");
        write("cap/uno.tex", "capitolo");
        write("main.aux", "ausiliario");
        write(".git/HEAD", "ref");
        ProjectMirror m(proj.path(), cache.path() + "/src");
        auto st = m.sync({{"main.tex", "bozza"}});
        QCOMPARE(st.copied, 2);
        auto read = [&](const QString &rel) {
            QFile f(cache.path() + "/src/" + rel);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<assente>");
        };
        QCOMPARE(read("main.tex"), QByteArray("bozza"));
        QCOMPARE(read("cap/uno.tex"), QByteArray("capitolo"));
        QCOMPARE(read("main.aux"), QByteArray("<assente>"));
        QCOMPARE(read(".git/HEAD"), QByteArray("<assente>"));
        QCOMPARE(m.sync({{"main.tex", "bozza"}}).copied, 0);
        QFile::remove(proj.path() + "/cap/uno.tex");
        QCOMPARE(m.sync({{"main.tex", "bozza"}}).removed, 1);
        QCOMPARE(read("cap/uno.tex"), QByteArray("<assente>"));
    }

    // Verifica WCAG 2.1 >= 4.5:1 per tutti i colori di testo in tema Chiaro e Scuro.
    void themeContrastWcag()
    {
        for (bool dark : {false, true}) {
            const ThemePalette p = ThemeManager::makePalette(dark);
            const char *mode = dark ? "dark" : "light";
            auto check = [&](const char *name, const QColor &fg, const QColor &bg) {
                const double r = ThemeManager::contrastRatio(fg, bg);
                QVERIFY2(r >= 4.5, qPrintable(QStringLiteral("[%1] %2 contrast %3 < 4.5 (%4 on %5)")
                                                  .arg(mode, name)
                                                  .arg(r, 0, 'f', 2)
                                                  .arg(fg.name(), bg.name())));
            };
            // Interfaccia
            check("fg/bg", p.fg, p.bg);
            check("fg/panelBg", p.fg, p.panelBg);
            check("fg/surfaceBg", p.fg, p.surfaceBg);
            check("fgMuted/bg", p.fgMuted, p.bg);
            check("fgMuted/panelBg", p.fgMuted, p.panelBg);
            check("fgMuted/surfaceBg", p.fgMuted, p.surfaceBg);
            check("marginFg/marginBg", p.marginFg, p.marginBg);
            check("accentFg/accentBg", p.accentFg, p.accentBg);
            check("accentText/bg", p.accentText, p.bg);
            check("accentText/panelBg", p.accentText, p.panelBg);
            check("accentText/surfaceBg", p.accentText, p.surfaceBg);
            check("selectionFg/selectionBg", p.selectionFg, p.selectionBg);
            check("fg/caretLine", p.fg, p.caretLine);
            check("errorFg/bg", p.errorFg, p.bg);
            check("errorFg/panelBg", p.errorFg, p.panelBg);
            check("warningFg/bg", p.warningFg, p.bg);
            check("warningFg/panelBg", p.warningFg, p.panelBg);
            check("successFg/bg", p.successFg, p.bg);
            check("successFg/surfaceBg", p.successFg, p.surfaceBg);
            check("infoBanner", p.infoBannerFg, p.infoBannerBg);
            check("diffAdd", p.diffAddFg, p.diffAddBg);
            check("diffDel", p.diffDelFg, p.diffDelBg);
            check("diffHunk", p.diffHunkFg, p.diffHunkBg);
            check("pdfFrame", p.pdfFrameFg, p.pdfFrameBg);

            // Sintassi su sfondo editor e caretLine
            check("synKeyword", p.synKeyword, p.bg);
            check("synType", p.synType, p.bg);
            check("synString", p.synString, p.bg);
            check("synComment", p.synComment, p.bg);
            check("synNumber", p.synNumber, p.bg);
            check("synFunction", p.synFunction, p.bg);
            check("synOperator", p.synOperator, p.bg);
            check("synPreproc", p.synPreproc, p.bg);
            check("synLatexCmd", p.synLatexCmd, p.bg);
            check("synLatexGroup", p.synLatexGroup, p.bg);
            check("synLatexSymbol", p.synLatexSymbol, p.bg);

            // Terminale + tutti i 16 colori ANSI
            check("termFg/termBg", p.termFg, p.termBg);
            for (int i = 0; i < 16; ++i)
                check(qPrintable(QStringLiteral("termAnsi[%1]").arg(i)), p.termAnsi[i], p.termBg);
        }
    }

    void languageProfileJsonAndVars()
    {
        const QByteArray json = R"({
            "id": "ruby_custom",
            "label": "Ruby Custom",
            "extensions": [".rb", "rake"],
            "highlight": "ruby",
            "keywords": ["def", "end"],
            "run": [{"program": "ruby", "args": ["-w", "{file}"], "cwd": "{fileDir}"}],
            "languageServer": {"program": "ruby-lsp", "args": []}
        })";
        LanguageProfile lp;
        QString err;
        QVERIFY(LanguageRegistry::parseProfileJson(QJsonDocument::fromJson(json).object(), lp, &err));
        QCOMPARE(lp.id, QString("ruby_custom"));
        QCOMPARE(lp.extensions, QStringList({".rb", ".rake"}));
        QCOMPARE(lp.runSteps.size(), 1);
        QCOMPARE(lp.languageServer.program, QString("ruby-lsp"));

        const QHash<QString, QString> vars{
            {"file", "/tmp/mio progetto/a.rb"},
            {"fileDir", "/tmp/mio progetto"}
        };
        const QStringList args = LanguageRegistry::substituteArgs(lp.runSteps.first().args, vars);
        QCOMPARE(args, QStringList({"-w", "/tmp/mio progetto/a.rb"}));
    }

    void naturalSortAndQuickOpen()
    {
        QVERIFY(FileExplorer::naturalCompare("cap2.tex", "cap10.tex") < 0);
        QVERIFY(FileExplorer::naturalCompare("file1.c", "file2.c") < 0);
        QVERIFY(FileExplorer::naturalCompare("Cap3.tex", "cap20.tex") < 0);
        QVERIFY(FileExplorer::naturalCompare("img9.png", "img010.png") < 0);
        QVERIFY(FileExplorer::naturalCompare("a.c", "a.c") == 0);
        QVERIFY(FileExplorer::naturalCompare("b", "A") > 0);
        QVERIFY(FileExplorer::naturalCompare("x", "x1") < 0);
        {
            // Deve valere anche con la lingua di sistema C/POSIX (installazioni minime, contenitori).
            const QLocale prev;
            QLocale::setDefault(QLocale::c());
            QVERIFY(FileExplorer::naturalCompare("cap2.tex", "cap10.tex") < 0);
            QLocale::setDefault(prev);
        }
        QVERIFY(FileExplorer::isExcludedDirName("target"));
        QVERIFY(FileExplorer::isExcludedDirName(".venv"));
        QVERIFY(FileExplorer::isExcludedDirName("node_modules"));
        QVERIFY(!FileExplorer::isExcludedDirName("src"));

        QVERIFY(QuickOpenDialog::matchScore("src/automi/dfa.c", "dfa") >
                QuickOpenDialog::matchScore("src/automi/altro_dfa_test.c", "dfa"));
        QVERIFY(QuickOpenDialog::matchScore("src/automi/dfa.c", "aut dfa") > 0);
        QVERIFY(QuickOpenDialog::matchScore("src/automi/dfa.c", "xyz") < 0);
    }

    void lineDiff()
    {
        const auto d = DiffView::computeLineDiff("a\nb\nc", "a\nB\nc\nd");
        bool sawRemB = false, sawAddB = false, sawAddD = false;
        for (const auto &l : d) {
            if (l.kind == DiffLine::Removed && l.text == "-b") sawRemB = true;
            if (l.kind == DiffLine::Added && l.text == "+B") sawAddB = true;
            if (l.kind == DiffLine::Added && l.text == "+d") sawAddD = true;
        }
        QVERIFY(sawRemB && sawAddB && sawAddD);
    }

    // Conversione UTF-8 <-> UTF-16 / UTF-8 con caratteri accentati ed emoji (spec §7).
    void lspUtf8Utf16Offsets()
    {
        // "città 🚀 x":
        // 'c'(1) 'i'(1) 't'(1) 't'(1) 'à'(2 bytes, 1 UTF-16) ' '(1) '🚀'(4 bytes, 2 UTF-16) ' '(1) 'x'(1)
        const QByteArray line = QStringLiteral("città 🚀 x").toUtf8();
        const int byteBeforeSpaceAfterEmoji = int(QStringLiteral("città 🚀").toUtf8().size()); // 4+2+1+4 = 11
        QCOMPARE(byteBeforeSpaceAfterEmoji, 11);

        // UTF-16: "città 🚀" ha 5 + 1 + 2 = 8 code units
        QCOMPARE(LspPositionCodec::utf8ByteToLspChar(line, byteBeforeSpaceAfterEmoji, LspPositionCodec::Encoding::Utf16), 8);
        QCOMPARE(LspPositionCodec::lspCharToUtf8Byte(line, 8, LspPositionCodec::Encoding::Utf16), 11);

        // UTF-8: identità
        QCOMPARE(LspPositionCodec::utf8ByteToLspChar(line, 11, LspPositionCodec::Encoding::Utf8), 11);
        QCOMPARE(LspPositionCodec::lspCharToUtf8Byte(line, 11, LspPositionCodec::Encoding::Utf8), 11);

        // Posizione su 'x' (byte 12, UTF-16 9)
        QCOMPARE(LspPositionCodec::utf8ByteToLspChar(line, 12, LspPositionCodec::Encoding::Utf16), 9);
        QCOMPARE(LspPositionCodec::lspCharToUtf8Byte(line, 9, LspPositionCodec::Encoding::Utf16), 12);
    }

    void terminalErrorParsingAndRunPlans()
    {
        QString file;
        int line = 0, col = 0;
        QVERIFY(TerminalWidget::parseErrorLocation("src/dfa.c:14:9: error: expected ';'", "/proj", file, line, col));
        QCOMPARE(file, QString("/proj/src/dfa.c"));
        QCOMPARE(line, 14);
        QCOMPARE(col, 8);

        QVERIFY(TerminalWidget::parseErrorLocation("  File \"/proj/app.py\", line 27, in main", "/proj", file, line, col));
        QCOMPARE(file, QString("/proj/app.py"));
        QCOMPARE(line, 27);

        // Verifica rilevamento target CMake (via File API), Cargo, Go, Python
        QTemporaryDir dir;
        QDir d(dir.path());
        {
            QFile m(d.filePath("main.c"));
            QVERIFY(m.open(QIODevice::WriteOnly));
            m.write("int main(void){return 0;}\n");
            QFile t(d.filePath("tool.c"));
            QVERIFY(t.open(QIODevice::WriteOnly));
            t.write("int main(void){return 0;}\n");
            QFile f(d.filePath("CMakeLists.txt"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("cmake_minimum_required(VERSION 3.16)\nproject(unit_demo C)\n"
                    "add_executable(dfa main.c)\nadd_executable(tool tool.c)\n");
        }
        const QStringList cTargets = RunController::detectProjectTargets(dir.path(), "c");
        QVERIFY(cTargets.contains("CMake: dfa"));
        QVERIFY(cTargets.contains("CMake: tool"));

        {
            QFile f(d.filePath("Cargo.toml"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[package]\nname=\"demo\"\n[[bin]]\nname=\"primo\"\n[[bin]]\nname=\"secondo\"\n");
        }
        const QStringList rTargets = RunController::detectProjectTargets(dir.path(), "rust");
        QVERIFY(rTargets.contains("Cargo --bin primo"));
        QVERIFY(rTargets.contains("Cargo --bin secondo"));
    }

    void gitPorcelainV2AndConflicts()
    {
        QByteArray raw;
        raw += "# branch.oid 1234567890abcdef"; raw.append('\0');
        raw += "# branch.head sviluppo"; raw.append('\0');
        raw += "# branch.upstream origin/sviluppo"; raw.append('\0');
        raw += "# branch.ab +2 -1"; raw.append('\0');
        raw += "1 M. N... 100644 100644 100644 aaa bbb src/staged.c"; raw.append('\0');
        raw += "1 MM N... 100644 100644 100644 aaa bbb src/partial.c"; raw.append('\0');
        raw += "1 .M N... 100644 100644 100644 aaa bbb src/unstaged.c"; raw.append('\0');
        raw += "? nuovo.py"; raw.append('\0');

        const GitStatusSnapshot st = GitClient::parsePorcelainV2(raw, "/repo");
        QCOMPARE(st.branch, QString("sviluppo"));
        QCOMPARE(st.upstream, QString("origin/sviluppo"));
        QCOMPARE(st.ahead, 2);
        QCOMPARE(st.behind, 1);
        QCOMPARE(st.files.size(), 4);
        QCOMPARE(st.files[0].checkState(), Qt::Checked);
        QCOMPARE(st.files[1].checkState(), Qt::PartiallyChecked);
        QCOMPARE(st.files[2].checkState(), Qt::Unchecked);
        QCOMPARE(st.files[3].checkState(), Qt::Unchecked);
        QVERIFY(st.files[3].untracked);

        const QString err = "error: Your local changes to the following files would be overwritten by checkout:\n"
                            "\tsrc/main.c\n"
                            "\tREADME.md\n"
                            "Please commit your changes or stash them before you switch branches.\n";
        QCOMPARE(GitClient::parseCheckoutConflictFiles(err), QStringList({"src/main.c", "README.md"}));
    }
};

QTEST_GUILESS_MAIN(UnitTests)
#include "unit_tests.moc"
