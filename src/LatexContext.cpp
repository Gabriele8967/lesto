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
