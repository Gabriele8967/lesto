#include "CompletionIndex.h"
#include "DiffView.h"
#include "FileExplorer.h"
#include "LanguageProfile.h"
#include "LatexContext.h"
#include "LogParser.h"
#include "ProjectMirror.h"
#include "QuickOpenDialog.h"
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
};

QTEST_GUILESS_MAIN(UnitTests)
#include "unit_tests.moc"
