#include "LatexContext.h"

#include <QRegularExpression>
#include <QSet>

namespace LatexContext {

static bool isLetter(QChar c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '@';
}

Completion detect(const QString &lineBefore)
{
    Completion result;
    const int n = lineBefore.size();

    // 1) Argomento di \ref{, \cite{, \begin{ ...
    int brace = lineBefore.lastIndexOf('{');
    if (brace >= 0 && lineBefore.indexOf('}', brace) < 0) {
        QString arg = lineBefore.mid(brace + 1);
        // per \cite{a,b,pre} completiamo l'ultima chiave
        int comma = arg.lastIndexOf(',');
        QString partial = comma >= 0 ? arg.mid(comma + 1).trimmed() : arg;
        static const QRegularExpression cmdRe(QStringLiteral("\\\\([A-Za-z]+)\\*?(\\[[^\\]]*\\])?$"));
        auto m = cmdRe.match(lineBefore.left(brace));
        if (m.hasMatch() && !partial.contains(' ')) {
            const QString cmd = m.captured(1);
            static const QSet<QString> refCmds{"ref", "eqref", "pageref", "autoref", "cref", "Cref", "nameref"};
            static const QSet<QString> citeCmds{"cite", "citep", "citet", "parencite", "textcite", "autocite", "nocite", "footcite"};
            if (refCmds.contains(cmd))
                result.kind = Kind::Label;
            else if (citeCmds.contains(cmd))
                result.kind = Kind::Citation;
            else if (cmd == "begin" || cmd == "end")
                result.kind = Kind::Environment;
            static const QSet<QString> pathCmds{"input", "include", "subfile", "includegraphics", "bibliography", "addbibresource",
                                                "usepackage", "RequirePackage", "documentclass", "lstinputlisting"};
            if (pathCmds.contains(cmd)) {
                result.kind = Kind::Path;
                result.command = cmd;
            }
            if (result.kind != Kind::None) {
                result.prefix = partial;
                result.prefixLength = partial.size();
                return result;
            }
        }
    }

    // 2) Nome di comando: \ seguito da almeno due lettere.
    int i = n;
    while (i > 0 && isLetter(lineBefore.at(i - 1)))
        --i;
    if (i > 0 && lineBefore.at(i - 1) == '\\' && n - i >= 2) {
        // "\\fra": la barra è preceduta da un'altra barra → è un a capo, non un comando
        int slashes = 0;
        for (int j = i - 1; j >= 0 && lineBefore.at(j) == '\\'; --j)
            ++slashes;
        if (slashes % 2 == 1) {
            result.kind = Kind::Command;
            result.prefix = lineBefore.mid(i - 1);
            result.prefixLength = result.prefix.size();
        }
    }
    return result;
}

bool isMathMode(const QString &before)
{
    static const QSet<QString> mathEnvs{
        "equation", "equation*", "align", "align*", "gather", "gather*",
        "multline", "multline*", "eqnarray", "eqnarray*", "math", "displaymath",
        "flalign", "flalign*", "alignat", "alignat*"};
    static const QSet<QString> textCmds{"text", "textrm", "textbf", "textit", "mbox", "intertext"};

    bool inMath = false;
    bool display = false;
    int depthText = -1; // profondità di graffe di un \text{...} dentro la matematica
    int braceDepth = 0;
    const int n = before.size();
    for (int i = 0; i < n; ++i) {
        QChar c = before.at(i);
        if (c == '%') { // commento fino a fine riga
            while (i < n && before.at(i) != '\n')
                ++i;
            continue;
        }
        if (c == '{') {
            ++braceDepth;
            continue;
        }
        if (c == '}') {
            if (depthText >= 0 && braceDepth == depthText)
                depthText = -1;
            --braceDepth;
            continue;
        }
        if (c == '$') {
            if (i + 1 < n && before.at(i + 1) == '$') {
                inMath = !inMath;
                display = inMath;
                ++i;
            } else if (!display) {
                inMath = !inMath;
            }
            continue;
        }
        if (c != '\\' || i + 1 >= n)
            continue;
        QChar d = before.at(i + 1);
        if (d == '[' || d == '(') {
            inMath = true;
            display = d == '[';
            ++i;
            continue;
        }
        if (d == ']' || d == ')') {
            inMath = false;
            display = false;
            ++i;
            continue;
        }
        if (!isLetter(d)) {
            ++i; // \$, \{, \\ e simili
            continue;
        }
        int j = i + 1;
        while (j < n && isLetter(before.at(j)))
            ++j;
        const QString cmd = before.mid(i + 1, j - i - 1);
        if ((cmd == "begin" || cmd == "end") && j < n && before.at(j) == '{') {
            int close = before.indexOf('}', j);
            if (close < 0) { // nome dell'ambiente non ancora chiuso
                i = n;
                break;
            }
            const QString env = before.mid(j + 1, close - j - 1);
            if (mathEnvs.contains(env)) {
                inMath = cmd == "begin";
                display = inMath;
            }
            i = close;
            continue;
        }
        if (inMath && textCmds.contains(cmd) && j < n && before.at(j) == '{' && depthText < 0)
            depthText = braceDepth + 1;
        i = j - 1;
    }
    return inMath && depthText < 0;
}

QString withoutComments(const QString &source)
{
    QString out = source;
    bool comment = false;
    for (int i = 0; i < out.size(); ++i) {
        const QChar c = out.at(i);
        if (c == '\n')
            comment = false;
        else if (comment)
            out[i] = ' ';
        else if (c == '\\')
            ++i; // \% non è un commento
        else if (c == '%') {
            comment = true;
            out[i] = ' ';
        }
    }
    return out;
}

bool usesPackage(const QString &source, const QString &package)
{
    const QRegularExpression re(QStringLiteral(R"re(\\(?:usepackage|RequirePackage)\s*(?:\[[^\]]*\])?\s*\{[^}]*(?<![\w-])%1(?![\w-]))re")
                                    .arg(QRegularExpression::escape(package)));
    return re.match(withoutComments(source)).hasMatch();
}

int packageInsertPoint(const QString &source)
{
    static const QRegularExpression re(QStringLiteral(R"re(^[ \t]*\\documentclass\s*(?:\[[^\]]*\])?\s*\{[^}]*\})re"),
                                       QRegularExpression::MultilineOption);
    const auto m = re.match(withoutComments(source));
    return m.hasMatch() ? int(m.capturedEnd()) : -1;
}

int groupEnd(const QString &s, int open)
{
    int depth = 0;
    for (int i = open; i < s.size(); ++i) {
        if (s.at(i) == '\\')
            ++i;
        else if (s.at(i) == '{')
            ++depth;
        else if (s.at(i) == '}' && --depth == 0)
            return i;
    }
    return -1;
}

namespace {
const QRegularExpression &literalBegin()
{
    static const QRegularExpression re(QStringLiteral(R"re(\\begin\{(verbatim\*?|Verbatim|lstlisting|minted|comment)\})re"));
    return re;
}
} // namespace

QString withoutLiterals(const QString &source)
{
    QString out = source;
    for (auto m = literalBegin().match(out); m.hasMatch();) {
        const int from = int(m.capturedEnd());
        const int end = int(out.indexOf("\\end{" + m.captured(1) + '}', from));
        const int to = end < 0 ? int(out.size()) : end;
        for (int i = from; i < to; ++i)
            if (out.at(i) != '\n')
                out[i] = ' ';
        m = literalBegin().match(out, to);
    }
    return out;
}

bool inLiteral(const QString &before)
{
    for (auto m = literalBegin().match(before); m.hasMatch();) {
        const int end = int(before.indexOf("\\end{" + m.captured(1) + '}', m.capturedEnd()));
        if (end < 0)
            return true;
        m = literalBegin().match(before, end);
    }
    return false;
}

namespace {
const QSet<QString> &mathEnvironments()
{
    static const QSet<QString> envs{"equation", "align", "gather", "multline", "eqnarray", "math",
                                    "displaymath", "flalign", "alignat"};
    return envs;
}

const QSet<QString> &codeEnvironments()
{
    static const QSet<QString> envs{"verbatim", "lstlisting", "minted", "tikzpicture", "Verbatim", "algorithmic", "tabular"};
    return envs;
}
} // namespace

QVector<Heading> headings(const QString &source)
{
    static const QStringList levels{"part", "chapter", "section", "subsection", "subsubsection", "paragraph"};
    static const QRegularExpression re(
        QStringLiteral(R"re(\\(part|chapter|section|subsection|subsubsection|paragraph)\*?\s*(?:\[[^\]]*\])?\s*\{)re"));
    static const QRegularExpression label(QStringLiteral(R"re(\\label\{[^}]*\})re"));
    const QString text = withoutComments(withoutLiterals(source));
    QVector<Heading> out;
    int line = 0, at = 0;
    for (auto it = re.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        const int open = int(m.capturedEnd()) - 1, close = groupEnd(text, open);
        if (close < 0 || close - open > 1000)
            continue;
        line += int(QStringView(text).mid(at, m.capturedStart() - at).count(QLatin1Char('\n')));
        at = int(m.capturedStart());
        const QString title = text.mid(open + 1, close - open - 1).remove(label).simplified();
        out.push_back({int(levels.indexOf(m.captured(1))), line, title.isEmpty() ? QStringLiteral("…") : title});
    }
    return out;
}

WordCount countWords(const QString &source)
{
    QString text = withoutComments(withoutLiterals(source));
    if (const int b = text.indexOf(QLatin1String("\\begin{document}")); b >= 0) {
        const int e = text.indexOf(QLatin1String("\\end{document}"), b);
        text = text.mid(b + 16, e < 0 ? -1 : e - b - 16);
    }
    WordCount out;
    bool math = false;
    for (const QString &line : text.split('\n')) {
        for (const auto &word : proseWords(line, math, &out.formulas)) {
            ++out.words;
            out.characters += word.second;
        }
    }
    return out;
}

QVector<QPair<int, int>> proseWords(const QString &line, bool &inMath, int *formulas)
{
    // Comandi il cui argomento non è prosa.
    static const QSet<QString> opaque{"begin", "end", "label", "ref", "eqref", "pageref", "autoref", "cref", "Cref", "nameref",
        "cite", "citep", "citet", "parencite", "textcite", "autocite", "nocite", "input", "include", "subfile",
        "includegraphics", "usepackage", "RequirePackage", "documentclass", "bibliography", "bibliographystyle",
        "addbibresource", "url", "href", "hypersetup", "geometry", "newcommand", "renewcommand", "providecommand",
        "DeclareMathOperator", "newtheorem", "setlength", "vspace", "hspace", "color", "textcolor", "definecolor", "texttt",
        "lstinputlisting", "lstset", "usetikzlibrary", "pagestyle", "thispagestyle", "selectlanguage", "foreignlanguage",
        "newenvironment", "theoremstyle", "graphicspath", "verb"};
    QVector<QPair<int, int>> words;
    const int n = line.size();
    int i = 0;
    while (i < n) {
        const QChar c = line.at(i);
        if (c == '%')
            break;
        if (c == '$') {
            const int next = i + 1 < n && line.at(i + 1) == '$' ? 2 : 1;
            inMath = !inMath;
            if (inMath && formulas)
                ++*formulas;
            i += next;
            continue;
        }
        if (c == '\\') {
            if (i + 1 >= n)
                break;
            const QChar d = line.at(i + 1);
            if (d == '[' || d == '(') {
                inMath = true;
                if (formulas)
                    ++*formulas;
                i += 2;
                continue;
            }
            if (d == ']' || d == ')') {
                inMath = false;
                i += 2;
                continue;
            }
            int j = i + 1;
            while (j < n && isLetter(line.at(j)))
                ++j;
            if (j == i + 1) { // \% \, \" e simili
                i += 2;
                continue;
            }
            const QString cmd = line.mid(i + 1, j - i - 1);
            i = j < n && line.at(j) == '*' ? j + 1 : j;
            if (cmd == QLatin1String("verb") && i < n) {
                const int close = line.indexOf(line.at(i), i + 1);
                i = close < 0 ? n : close + 1;
                continue;
            }
            if (cmd == QLatin1String("begin") || cmd == QLatin1String("end")) {
                static const QRegularExpression name(QStringLiteral(R"re(^\{([A-Za-z]+)\*?\})re"));
                const auto m = name.match(line.mid(i));
                if (m.hasMatch() && (mathEnvironments().contains(m.captured(1)) || codeEnvironments().contains(m.captured(1))))
                    inMath = cmd == QLatin1String("begin");
                if (m.hasMatch() && formulas && cmd == QLatin1String("begin") && mathEnvironments().contains(m.captured(1)))
                    ++*formulas;
            }
            // Argomenti facoltativi, e quelli obbligatori se non contengono prosa.
            while (i < n && (line.at(i) == '[' || (line.at(i) == '{' && opaque.contains(cmd)))) {
                const int close = line.at(i) == '[' ? int(line.indexOf(']', i)) : groupEnd(line, i);
                if (close < 0)
                    return words;
                i = close + 1;
                if (cmd == QLatin1String("href") || cmd == QLatin1String("textcolor") || cmd == QLatin1String("foreignlanguage"))
                    break; // il secondo argomento è testo
            }
            continue;
        }
        if (c.isLetter()) {
            int j = i;
            while (j < n && (line.at(j).isLetter() || line.at(j).isMark() ||
                             ((line.at(j) == '\'' || line.at(j) == QChar(0x2019)) && j + 1 < n && line.at(j + 1).isLetter())))
                ++j;
            if (!inMath)
                words.push_back({i, j - i});
            i = j;
            continue;
        }
        if (c.isDigit()) { // 3cm, 2x: non sono parole
            while (i < n && line.at(i).isLetterOrNumber())
                ++i;
            continue;
        }
        ++i;
    }
    return words;
}

QString detectEngine(const QString &source)
{
    static const QRegularExpression magic(
        QStringLiteral("^\\s*%\\s*!\\s*TEX\\s+(?:TS-)?program\\s*=\\s*([A-Za-z]+)"),
        QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    auto m = magic.match(source.left(4000));
    if (m.hasMatch()) {
        QString p = m.captured(1).toLower();
        if (p == "xelatex" || p == "lualatex" || p == "pdflatex")
            return p;
    }
    static const QRegularExpression fontspec(QStringLiteral("^[^%\\n]*\\\\usepackage(\\[[^\\]]*\\])?\\{[^}]*\\b(fontspec|unicode-math)\\b"),
                                             QRegularExpression::MultilineOption);
    if (fontspec.match(source).hasMatch())
        return "xelatex";
    static const QRegularExpression lua(QStringLiteral("^[^%\\n]*\\\\usepackage(\\[[^\\]]*\\])?\\{[^}]*\\b(luacode|luatexbase)\\b"),
                                        QRegularExpression::MultilineOption);
    if (lua.match(source).hasMatch())
        return "lualatex";
    return "pdflatex";
}

QStringList labels(const QString &source)
{
    static const QRegularExpression re(QStringLiteral("\\\\label\\{([^}]+)\\}"));
    QStringList out;
    QSet<QString> seen;
    for (auto it = re.globalMatch(source); it.hasNext();) {
        QString l = it.next().captured(1).trimmed();
        if (!seen.contains(l)) {
            seen.insert(l);
            out << l;
        }
    }
    return out;
}

QStringList bibliographyFiles(const QString &source)
{
    static const QRegularExpression re(QStringLiteral("^[^%\\n]*\\\\(bibliography|addbibresource)(\\[[^\\]]*\\])?\\{([^}]+)\\}"),
                                       QRegularExpression::MultilineOption);
    QStringList out;
    for (auto it = re.globalMatch(source); it.hasNext();) {
        auto m = it.next();
        for (QString f : m.captured(3).split(',', Qt::SkipEmptyParts)) {
            f = f.trimmed();
            if (!f.endsWith(".bib"))
                f += ".bib";
            out << f;
        }
    }
    return out;
}

QStringList bibKeys(const QString &bibContent)
{
    static const QRegularExpression re(QStringLiteral("@([A-Za-z]+)\\s*[{(]\\s*([^,\\s]+)\\s*,"));
    QStringList out;
    for (auto it = re.globalMatch(bibContent); it.hasNext();) {
        auto m = it.next();
        QString type = m.captured(1).toLower();
        if (type == "comment" || type == "string" || type == "preamble")
            continue;
        out << m.captured(2);
    }
    return out;
}

} // namespace LatexContext
