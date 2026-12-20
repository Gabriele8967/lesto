#include "CodeLexer.h"

#include <Qsci/qscilexerbash.h>
#include <Qsci/qscilexercmake.h>
#include <Qsci/qscilexercpp.h>
#include <Qsci/qscilexercss.h>
#include <Qsci/qscilexerdiff.h>
#include <Qsci/qscilexerhtml.h>
#include <Qsci/qscilexerjavascript.h>
#include <Qsci/qscilexerjson.h>
#include <Qsci/qscilexermarkdown.h>
#include <Qsci/qscilexerpython.h>
#include <Qsci/qscilexerruby.h>
#include <Qsci/qscilexersql.h>
#include <Qsci/qscilexertex.h>
#include <Qsci/qscilexerxml.h>
#include <Qsci/qscilexeryaml.h>
#include <Qsci/qsciscintilla.h>

GenericCodeLexer::GenericCodeLexer(const LanguageProfile &profile, QObject *parent)
    : QsciLexerCustom(parent),
      m_langBytes(profile.label.toUtf8()),
      m_lineComment(profile.lineComment),
      m_blockStart(profile.blockCommentStart),
      m_blockEnd(profile.blockCommentEnd),
      m_isRust(profile.highlight == QLatin1String("rust") || profile.id == QLatin1String("rust"))
{
    for (const QString &k : profile.keywords)
        m_keywords.insert(k);
    for (const QString &t : profile.types)
        m_types.insert(t);
    if (m_lineComment.isEmpty() && m_blockStart.isEmpty()) {
        m_lineComment = QStringLiteral("//");
        m_blockStart = QStringLiteral("/*");
        m_blockEnd = QStringLiteral("*/");
    }
}

QString GenericCodeLexer::description(int style) const
{
    switch (style) {
    case Default: return QStringLiteral("Default");
    case Comment: return QStringLiteral("Comment");
    case String: return QStringLiteral("String");
    case Number: return QStringLiteral("Number");
    case Keyword: return QStringLiteral("Keyword");
    case Type: return QStringLiteral("Type");
    case Attribute: return QStringLiteral("Attribute");
    case Function: return QStringLiteral("Function");
    case Operator: return QStringLiteral("Operator");
    default: return {};
    }
}

static bool isIdentStart(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool isIdentCont(unsigned char c)
{
    return isIdentStart(c) || (c >= '0' && c <= '9');
}

void GenericCodeLexer::styleText(int start, int end)
{
    if (!editor() || end <= start)
        return;

    // Estende indietro all'inizio della riga per mantenere coerente lo stato.
    const int line = int(editor()->SendScintilla(QsciScintillaBase::SCI_LINEFROMPOSITION, start));
    start = int(editor()->SendScintilla(QsciScintillaBase::SCI_POSITIONFROMLINE, line));
    const int len = end - start;
    if (len <= 0)
        return;

    const QByteArray data = editor()->text(start, end).toUtf8();
    const int n = data.size();
    if (n <= 0)
        return;

    // Verifica se la riga precedente termina dentro un commento a blocco.
    bool inBlockComment = false;
    if (line > 0 && !m_blockStart.isEmpty()) {
        const int prevEnd = start - 1;
        if (prevEnd >= 0) {
            const int prevStyle = int(editor()->SendScintilla(QsciScintillaBase::SCI_GETSTYLEAT, prevEnd));
            if (prevStyle == Comment) {
                // Controlla se la riga precedente aveva effettivamente un blocco aperto non chiuso.
                const int prevStart = int(editor()->SendScintilla(QsciScintillaBase::SCI_POSITIONFROMLINE, line - 1));
                const QByteArray prevLine = editor()->text(prevStart, start).toUtf8();
                const int openIdx = prevLine.lastIndexOf(m_blockStart.toUtf8());
                const int closeIdx = prevLine.lastIndexOf(m_blockEnd.toUtf8());
                if (openIdx > closeIdx || (openIdx < 0 && closeIdx < 0 && !prevLine.trimmed().startsWith(m_lineComment.toUtf8())))
                    inBlockComment = true;
            }
        }
    }

    const QByteArray lc = m_lineComment.toUtf8();
    const QByteArray bs = m_blockStart.toUtf8();
    const QByteArray be = m_blockEnd.toUtf8();

    startStyling(start);
    int i = 0;
    while (i < n) {
        if (inBlockComment) {
            int close = be.isEmpty() ? -1 : data.indexOf(be, i);
            if (close < 0) {
                setStyling(n - i, Comment);
                break;
            }
            const int span = close + be.size() - i;
            setStyling(span, Comment);
            i += span;
            inBlockComment = false;
            continue;
        }

        // Commento a blocco
        if (!bs.isEmpty() && i + bs.size() <= n && memcmp(data.constData() + i, bs.constData(), size_t(bs.size())) == 0) {
            int close = be.isEmpty() ? -1 : data.indexOf(be, i + bs.size());
            if (close < 0) {
                setStyling(n - i, Comment);
                inBlockComment = true;
                break;
            }
            const int span = close + be.size() - i;
            setStyling(span, Comment);
            i += span;
            continue;
        }

        // Commento su riga
        if (!lc.isEmpty() && i + lc.size() <= n && memcmp(data.constData() + i, lc.constData(), size_t(lc.size())) == 0) {
            int nl = data.indexOf('\n', i);
            const int span = (nl < 0 ? n : nl) - i;
            setStyling(span, Comment);
            i += span;
            continue;
        }

        const unsigned char c = static_cast<unsigned char>(data.at(i));

        // Attributo Rust #[...] o decoratore @...
        if ((m_isRust && c == '#' && i + 1 < n && (data.at(i + 1) == '[' || data.at(i + 1) == '!')) || c == '@') {
            int j = i + 1;
            if (c == '#') {
                while (j < n && data.at(j) != ']' && data.at(j) != '\n')
                    ++j;
                if (j < n && data.at(j) == ']')
                    ++j;
            } else {
                while (j < n && isIdentCont(static_cast<unsigned char>(data.at(j))))
                    ++j;
            }
            setStyling(j - i, Attribute);
            i = j;
            continue;
        }

        // Stringhe "..." o `...` (Go raw string) o char '...'
        if (c == '"' || c == '`' || (c == '\'' && !m_isRust)) {
            int j = i + 1;
            while (j < n) {
                const char ch = data.at(j);
                if (c != '`' && ch == '\\' && j + 1 < n) {
                    j += 2;
                    continue;
                }
                ++j;
                if (static_cast<unsigned char>(ch) == c)
                    break;
                if (c != '`' && ch == '\n')
                    break;
            }
            setStyling(j - i, String);
            i = j;
            continue;
        }

        // Carattere Rust 'a' vs lifetime 'a
        if (m_isRust && c == '\'') {
            int j = i + 1;
            if (j < n && data.at(j) == '\\')
                j += 2;
            else if (j < n)
                ++j;
            if (j < n && data.at(j) == '\'') {
                ++j;
                setStyling(j - i, String);
                i = j;
                continue;
            }
            // Lifetime 'a
            j = i + 1;
            while (j < n && isIdentCont(static_cast<unsigned char>(data.at(j))))
                ++j;
            setStyling(j - i, Attribute);
            i = j;
            continue;
        }

        // Numeri
        if (c >= '0' && c <= '9') {
            int j = i + 1;
            while (j < n) {
                const unsigned char ch = static_cast<unsigned char>(data.at(j));
                if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F') ||
                    ch == 'x' || ch == 'X' || ch == 'b' || ch == 'o' || ch == '_' || ch == '.')
                    ++j;
                else
                    break;
            }
            setStyling(j - i, Number);
            i = j;
            continue;
        }

        // Identificatori, parole chiave, tipi, macro Rust (println!), funzioni
        if (isIdentStart(c)) {
            int j = i + 1;
            while (j < n && isIdentCont(static_cast<unsigned char>(data.at(j))))
                ++j;
            const QString word = QString::fromUtf8(data.constData() + i, j - i);
            int style = Default;
            if (m_isRust && j < n && data.at(j) == '!') {
                ++j;
                style = Attribute;
            } else if (m_keywords.contains(word)) {
                style = Keyword;
            } else if (m_types.contains(word)) {
                style = Type;
            } else {
                // Controlla se è una chiamata di funzione foo(
                int k = j;
                while (k < n && data.at(k) == ' ')
                    ++k;
                if (k < n && data.at(k) == '(')
                    style = Function;
            }
            setStyling(j - i, style);
            i = j;
            continue;
        }

        // Operatori e punteggiatura
        if (strchr("+-*/%=!<>&|^~?:;,.()[]{}", c) != nullptr) {
            setStyling(1, Operator);
            ++i;
            continue;
        }

        setStyling(1, Default);
        ++i;
    }
}

namespace CodeLexer {

QsciLexer *createForProfile(const LanguageProfile &profile, QObject *parent)
{
    const QString h = profile.highlight.toLower();
    if (h == QLatin1String("latex") || h == QLatin1String("tex"))
        return new QsciLexerTeX(parent);
    if (h == QLatin1String("c") || h == QLatin1String("cpp") || h == QLatin1String("c++"))
        return new QsciLexerCPP(parent);
    if (h == QLatin1String("python") || h == QLatin1String("py"))
        return new QsciLexerPython(parent);
    if (h == QLatin1String("javascript") || h == QLatin1String("js") || h == QLatin1String("typescript"))
        return new QsciLexerJavaScript(parent);
    if (h == QLatin1String("json"))
        return new QsciLexerJSON(parent);
    if (h == QLatin1String("markdown") || h == QLatin1String("md"))
        return new QsciLexerMarkdown(parent);
    if (h == QLatin1String("bash") || h == QLatin1String("sh") || h == QLatin1String("shell"))
        return new QsciLexerBash(parent);
    if (h == QLatin1String("cmake"))
        return new QsciLexerCMake(parent);
    if (h == QLatin1String("yaml") || h == QLatin1String("yml"))
        return new QsciLexerYAML(parent);
    if (h == QLatin1String("html"))
        return new QsciLexerHTML(parent);
    if (h == QLatin1String("css"))
        return new QsciLexerCSS(parent);
    if (h == QLatin1String("ruby") || h == QLatin1String("rb"))
        return new QsciLexerRuby(parent);
    if (h == QLatin1String("sql"))
        return new QsciLexerSQL(parent);
    if (h == QLatin1String("xml"))
        return new QsciLexerXML(parent);
    if (h == QLatin1String("diff"))
        return new QsciLexerDiff(parent);
    if (h == QLatin1String("text") || h == QLatin1String("plain") || h.isEmpty())
        return nullptr;

    // Rust, Go e qualsiasi linguaggio personalizzato JSON usano GenericCodeLexer.
    return new GenericCodeLexer(profile, parent);
}

void applyTheme(QsciLexer *lexer, const ThemePalette &p, const QFont &font)
{
    if (!lexer)
        return;

    lexer->setDefaultFont(font);
    lexer->setFont(font);
    lexer->setDefaultPaper(p.bg);
    lexer->setDefaultColor(p.fg);
    lexer->setPaper(p.bg, -1);
    lexer->setColor(p.fg, -1);

    QFont bold = font;
    bold.setBold(true);
    QFont italic = font;
    italic.setItalic(true);

    if (auto *tex = qobject_cast<QsciLexerTeX *>(lexer)) {
        tex->setColor(p.fg, QsciLexerTeX::Default);
        tex->setColor(p.synLatexSymbol, QsciLexerTeX::Special);
        tex->setColor(p.synLatexGroup, QsciLexerTeX::Group);
        tex->setColor(p.synLatexSymbol, QsciLexerTeX::Symbol);
        tex->setColor(p.synLatexCmd, QsciLexerTeX::Command);
        tex->setColor(p.fg, QsciLexerTeX::Text);
        // Commenti LaTeX (stile 5 in Scintilla SCLEX_TEX, non sempre esposto in enum)
        tex->setColor(p.synComment, 5);
        tex->setFont(italic, 5);
        tex->setFont(bold, QsciLexerTeX::Command);
    } else if (auto *gen = qobject_cast<GenericCodeLexer *>(lexer)) {
        gen->setColor(p.fg, GenericCodeLexer::Default);
        gen->setColor(p.synComment, GenericCodeLexer::Comment);
        gen->setFont(italic, GenericCodeLexer::Comment);
        gen->setColor(p.synString, GenericCodeLexer::String);
        gen->setColor(p.synNumber, GenericCodeLexer::Number);
        gen->setColor(p.synKeyword, GenericCodeLexer::Keyword);
        gen->setFont(bold, GenericCodeLexer::Keyword);
        gen->setColor(p.synType, GenericCodeLexer::Type);
        gen->setColor(p.synPreproc, GenericCodeLexer::Attribute);
        gen->setColor(p.synFunction, GenericCodeLexer::Function);
        gen->setColor(p.synOperator, GenericCodeLexer::Operator);
    } else if (auto *cpp = qobject_cast<QsciLexerCPP *>(lexer)) {
        cpp->setColor(p.fg, QsciLexerCPP::Default);
        cpp->setColor(p.synComment, QsciLexerCPP::Comment);
        cpp->setColor(p.synComment, QsciLexerCPP::CommentLine);
        cpp->setColor(p.synComment, QsciLexerCPP::CommentDoc);
        cpp->setColor(p.synComment, QsciLexerCPP::CommentLineDoc);
        cpp->setFont(italic, QsciLexerCPP::Comment);
        cpp->setFont(italic, QsciLexerCPP::CommentLine);
        cpp->setColor(p.synNumber, QsciLexerCPP::Number);
        cpp->setColor(p.synKeyword, QsciLexerCPP::Keyword);
        cpp->setFont(bold, QsciLexerCPP::Keyword);
        cpp->setColor(p.synString, QsciLexerCPP::DoubleQuotedString);
        cpp->setColor(p.synString, QsciLexerCPP::SingleQuotedString);
        cpp->setColor(p.synString, QsciLexerCPP::RawString);
        cpp->setColor(p.synPreproc, QsciLexerCPP::PreProcessor);
        cpp->setColor(p.synOperator, QsciLexerCPP::Operator);
        cpp->setColor(p.fg, QsciLexerCPP::Identifier);
        cpp->setColor(p.synType, QsciLexerCPP::KeywordSet2);
        cpp->setColor(p.synType, QsciLexerCPP::GlobalClass);
        cpp->setColor(p.errorFg, QsciLexerCPP::UnclosedString);
    } else if (auto *py = qobject_cast<QsciLexerPython *>(lexer)) {
        py->setColor(p.fg, QsciLexerPython::Default);
        py->setColor(p.synComment, QsciLexerPython::Comment);
        py->setColor(p.synComment, QsciLexerPython::CommentBlock);
        py->setFont(italic, QsciLexerPython::Comment);
        py->setColor(p.synNumber, QsciLexerPython::Number);
        py->setColor(p.synString, QsciLexerPython::DoubleQuotedString);
        py->setColor(p.synString, QsciLexerPython::SingleQuotedString);
        py->setColor(p.synString, QsciLexerPython::TripleSingleQuotedString);
        py->setColor(p.synString, QsciLexerPython::TripleDoubleQuotedString);
        py->setColor(p.synString, QsciLexerPython::DoubleQuotedFString);
        py->setColor(p.synString, QsciLexerPython::SingleQuotedFString);
        py->setColor(p.synKeyword, QsciLexerPython::Keyword);
        py->setFont(bold, QsciLexerPython::Keyword);
        py->setColor(p.synType, QsciLexerPython::ClassName);
        py->setColor(p.synFunction, QsciLexerPython::FunctionMethodName);
        py->setColor(p.synOperator, QsciLexerPython::Operator);
        py->setColor(p.synPreproc, QsciLexerPython::Decorator);
        py->setColor(p.errorFg, QsciLexerPython::UnclosedString);
    } else if (auto *json = qobject_cast<QsciLexerJSON *>(lexer)) {
        json->setColor(p.fg, QsciLexerJSON::Default);
        json->setColor(p.synNumber, QsciLexerJSON::Number);
        json->setColor(p.synString, QsciLexerJSON::String);
        json->setColor(p.synKeyword, QsciLexerJSON::Property);
        json->setColor(p.synType, QsciLexerJSON::Keyword);
        json->setColor(p.synComment, QsciLexerJSON::CommentLine);
        json->setColor(p.synComment, QsciLexerJSON::CommentBlock);
        json->setColor(p.synOperator, QsciLexerJSON::Operator);
        json->setColor(p.errorFg, QsciLexerJSON::Error);
    } else if (auto *md = qobject_cast<QsciLexerMarkdown *>(lexer)) {
        md->setColor(p.fg, QsciLexerMarkdown::Default);
        md->setColor(p.synKeyword, QsciLexerMarkdown::Header1);
        md->setColor(p.synKeyword, QsciLexerMarkdown::Header2);
        md->setColor(p.synKeyword, QsciLexerMarkdown::Header3);
        md->setFont(bold, QsciLexerMarkdown::Header1);
        md->setFont(bold, QsciLexerMarkdown::Header2);
        md->setColor(p.synString, QsciLexerMarkdown::CodeBackticks);
        md->setColor(p.synString, QsciLexerMarkdown::CodeBlock);
        md->setColor(p.accentText, QsciLexerMarkdown::Link);
        md->setColor(p.synComment, QsciLexerMarkdown::BlockQuote);
    } else if (auto *sh = qobject_cast<QsciLexerBash *>(lexer)) {
        sh->setColor(p.synComment, QsciLexerBash::Comment);
        sh->setColor(p.synNumber, QsciLexerBash::Number);
        sh->setColor(p.synKeyword, QsciLexerBash::Keyword);
        sh->setColor(p.synString, QsciLexerBash::DoubleQuotedString);
        sh->setColor(p.synString, QsciLexerBash::SingleQuotedString);
        sh->setColor(p.synType, QsciLexerBash::Scalar);
        sh->setColor(p.synOperator, QsciLexerBash::Operator);
    } else if (auto *cm = qobject_cast<QsciLexerCMake *>(lexer)) {
        cm->setColor(p.synComment, QsciLexerCMake::Comment);
        cm->setColor(p.synString, QsciLexerCMake::String);
        cm->setColor(p.synFunction, QsciLexerCMake::Function);
        cm->setColor(p.synType, QsciLexerCMake::Variable);
        cm->setColor(p.synKeyword, QsciLexerCMake::KeywordSet3);
    } else if (auto *ym = qobject_cast<QsciLexerYAML *>(lexer)) {
        ym->setColor(p.synComment, QsciLexerYAML::Comment);
        ym->setColor(p.synKeyword, QsciLexerYAML::Identifier);
        ym->setColor(p.synType, QsciLexerYAML::Keyword);
        ym->setColor(p.synNumber, QsciLexerYAML::Number);
        ym->setColor(p.synString, QsciLexerYAML::TextBlockMarker);
    } else if (auto *rb = qobject_cast<QsciLexerRuby *>(lexer)) {
        rb->setColor(p.synComment, QsciLexerRuby::Comment);
        rb->setColor(p.synNumber, QsciLexerRuby::Number);
        rb->setColor(p.synKeyword, QsciLexerRuby::Keyword);
        rb->setColor(p.synString, QsciLexerRuby::DoubleQuotedString);
        rb->setColor(p.synString, QsciLexerRuby::SingleQuotedString);
        rb->setColor(p.synType, QsciLexerRuby::ClassName);
        rb->setColor(p.synFunction, QsciLexerRuby::FunctionMethodName);
        rb->setColor(p.synPreproc, QsciLexerRuby::Symbol);
    } else if (auto *sql = qobject_cast<QsciLexerSQL *>(lexer)) {
        sql->setColor(p.synComment, QsciLexerSQL::Comment);
        sql->setColor(p.synComment, QsciLexerSQL::CommentLine);
        sql->setColor(p.synNumber, QsciLexerSQL::Number);
        sql->setColor(p.synKeyword, QsciLexerSQL::Keyword);
        sql->setColor(p.synString, QsciLexerSQL::SingleQuotedString);
        sql->setColor(p.synString, QsciLexerSQL::DoubleQuotedString);
    } else if (auto *diff = qobject_cast<QsciLexerDiff *>(lexer)) {
        diff->setColor(p.diffAddFg, QsciLexerDiff::LineAdded);
        diff->setPaper(p.diffAddBg, QsciLexerDiff::LineAdded);
        diff->setColor(p.diffDelFg, QsciLexerDiff::LineRemoved);
        diff->setPaper(p.diffDelBg, QsciLexerDiff::LineRemoved);
        diff->setColor(p.diffHunkFg, QsciLexerDiff::Position);
        diff->setPaper(p.diffHunkBg, QsciLexerDiff::Position);
        diff->setColor(p.synKeyword, QsciLexerDiff::Header);
    } else if (auto *html = qobject_cast<QsciLexerHTML *>(lexer)) {
        html->setColor(p.synKeyword, QsciLexerHTML::Tag);
        html->setColor(p.synType, QsciLexerHTML::Attribute);
        html->setColor(p.synString, QsciLexerHTML::HTMLDoubleQuotedString);
        html->setColor(p.synString, QsciLexerHTML::HTMLSingleQuotedString);
        html->setColor(p.synComment, QsciLexerHTML::HTMLComment);
    } else if (auto *css = qobject_cast<QsciLexerCSS *>(lexer)) {
        css->setColor(p.synKeyword, QsciLexerCSS::Tag);
        css->setColor(p.synType, QsciLexerCSS::ClassSelector);
        css->setColor(p.synFunction, QsciLexerCSS::CSS1Property);
        css->setColor(p.synFunction, QsciLexerCSS::CSS2Property);
        css->setColor(p.synFunction, QsciLexerCSS::CSS3Property);
        css->setColor(p.synNumber, QsciLexerCSS::Value);
        css->setColor(p.synComment, QsciLexerCSS::Comment);
    }
}

} // namespace CodeLexer
