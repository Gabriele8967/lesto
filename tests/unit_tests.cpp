#include "CompletionIndex.h"
#include "LatexContext.h"
#include "LogParser.h"
#include "ProjectMirror.h"

#include <QDir>
#include <QFile>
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
        QCOMPARE(LatexContext::detect("a capo \\\\fr").kind, Kind::None); // "\\" è un a capo
        QCOMPARE(LatexContext::detect("\\f").kind, Kind::None);           // serve almeno due lettere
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
        // in modalità testo i simboli matematici scendono sotto i comandi di testo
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
        // Secondo giro senza modifiche: nessuna copia.
        QCOMPARE(m.sync({{"main.tex", "bozza"}}).copied, 0);
        // Un file rimosso dal progetto sparisce dalla copia.
        QFile::remove(proj.path() + "/cap/uno.tex");
        QCOMPARE(m.sync({{"main.tex", "bozza"}}).removed, 1);
        QCOMPARE(read("cap/uno.tex"), QByteArray("<assente>"));
    }
};

QTEST_GUILESS_MAIN(UnitTests)
#include "unit_tests.moc"
