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

#include <cstring>

namespace {
// Stati salvati per riga tramite SCI_SETLINESTATE / SCI_GETLINESTATE:
// 0        = codice normale
// 1..15    = dentro commento a blocco a profondità d (supporta commenti annidati Rust/Haskell/Kotlin/Swift)
// 16       = dentro stringa multiriga """..."""
// 17       = dentro stringa multiriga '''...'''
// 18       = dentro stringa multiriga `...`
// 19       = dentro stringa multiriga Lua [[...]]
// 20..27   = dentro raw string Rust r#"..."# con (state - 20) simboli '#'
constexpr int kStateNormal = 0;
constexpr int kStateCommentMin = 1;
constexpr int kStateCommentMax = 15;
constexpr int kStateTripleDouble = 16;
constexpr int kStateTripleSingle = 17;
constexpr int kStateBacktick = 18;
constexpr int kStateLuaLongStr = 19;
constexpr int kStateRustRawBase = 20;
constexpr int kStateRustRawMax = 27;

bool isIdentStart(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isIdentCont(unsigned char c)
{
    return isIdentStart(c) || (c >= '0' && c <= '9');
}

bool matchAt(const QByteArray &data, int pos, const QByteArray &pat)
{
    return !pat.isEmpty() && pos + pat.size() <= data.size() &&
           std::memcmp(data.constData() + pos, pat.constData(), size_t(pat.size())) == 0;
}
} // namespace

GenericCodeLexer::GenericCodeLexer(const LanguageProfile &profile, QObject *parent)
    : QsciLexerCustom(parent),
      m_langBytes(profile.label.toUtf8()),
      m_lineComment(profile.lineComment.toUtf8()),
      m_blockStart(profile.blockCommentStart.toUtf8()),
      m_blockEnd(profile.blockCommentEnd.toUtf8()),
      m_caseInsensitive(profile.caseInsensitiveKeywords),
      m_nestedComments(profile.nestedBlockComments),
      m_supportsRawStrings(profile.supportsRawStrings),
      m_supportsBacktick(profile.supportsBacktickStrings),
      m_supportsTripleQuotes(profile.supportsTripleQuotes)
{
    const QString h = profile.highlight.toLower();
    m_isRust = (h == QLatin1String("rust") || profile.id == QLatin1String("rust"));
    m_isLua = (h == QLatin1String("lua") || profile.id == QLatin1String("lua"));
    m_isTomlIni = (h == QLatin1String("toml") || h == QLatin1String("ini"));
    m_isMakefile = (h == QLatin1String("makefile"));
    m_isDockerfile = (h == QLatin1String("dockerfile"));
    m_isAssembly = (h == QLatin1String("assembly"));
    m_isPhp = (h == QLatin1String("php"));
    m_hasDollarVars = (m_isPhp || h == QLatin1String("perl") || h == QLatin1String("powershell") ||
                       m_isMakefile || m_isDockerfile);

    if (m_isTomlIni)
        m_altLineComment = ";";
    else if (m_isPhp)
        m_altLineComment = "#";
    else if (m_isAssembly)
        m_altLineComment = "#";

    for (const QString &k : profile.keywords) {
        QByteArray b = k.toUtf8();
        if (m_caseInsensitive)
            b = b.toLower();
        m_keywords.insert(b);
    }
    for (const QString &t : profile.types) {
        QByteArray b = t.toUtf8();
        if (m_caseInsensitive)
            b = b.toLower();
        m_types.insert(b);
    }
    if (m_lineComment.isEmpty() && m_blockStart.isEmpty()) {
        m_lineComment = "//";
        m_blockStart = "/*";
        m_blockEnd = "*/";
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

void GenericCodeLexer::styleText(int start, int end)
{
    if (!editor() || end <= start)
        return;

    const int firstLine = int(editor()->SendScintilla(QsciScintillaBase::SCI_LINEFROMPOSITION, start));
    const int lastLine = int(editor()->SendScintilla(QsciScintillaBase::SCI_LINEFROMPOSITION, end));
    const int totalLines = int(editor()->SendScintilla(QsciScintillaBase::SCI_GETLINECOUNT));

    int state = (firstLine > 0) ? int(editor()->SendScintilla(QsciScintillaBase::SCI_GETLINESTATE, firstLine - 1))
                                : kStateNormal;

    for (int line = firstLine; line <= qMin(lastLine, totalLines - 1); ++line) {
        const int lineStart = int(editor()->SendScintilla(QsciScintillaBase::SCI_POSITIONFROMLINE, line));
        const int lineEnd = (line + 1 < totalLines)
                                ? int(editor()->SendScintilla(QsciScintillaBase::SCI_POSITIONFROMLINE, line + 1))
                                : int(editor()->SendScintilla(QsciScintillaBase::SCI_GETLENGTH));
        const int n = lineEnd - lineStart;
        if (n <= 0) {
            editor()->SendScintilla(QsciScintillaBase::SCI_SETLINESTATE, line, state);
            continue;
        }

        if (m_lineBuf.size() < n + 1)
            m_lineBuf.resize(n + 1);
        editor()->SendScintilla(QsciScintillaBase::SCI_GETTEXTRANGE, long(lineStart), long(lineEnd), m_lineBuf.data());
        const QByteArray data = QByteArray::fromRawData(m_lineBuf.constData(), n);
        const int len = n;
        startStyling(lineStart);

        bool atLineCodeStart = true;
        int i = 0;

        while (i < len) {
            // ---------------- Stati multiriga attivi ----------------
            if (state >= kStateCommentMin && state <= kStateCommentMax) {
                int j = i;
                while (j < len) {
                    if (m_nestedComments && matchAt(data, j, m_blockStart) && state < kStateCommentMax) {
                        ++state;
                        j += m_blockStart.size();
                        continue;
                    }
                    if (matchAt(data, j, m_blockEnd)) {
                        --state;
                        j += m_blockEnd.size();
                        if (state == kStateNormal)
                            break;
                        continue;
                    }
                    ++j;
                }
                setStyling(j - i, Comment);
                i = j;
                continue;
            }

            if (state == kStateTripleDouble || state == kStateTripleSingle) {
                const QByteArray delim = (state == kStateTripleDouble) ? QByteArrayLiteral("\"\"\"")
                                                                       : QByteArrayLiteral("'''");
                int j = i;
                while (j < len) {
                    if (data.at(j) == '\\' && j + 1 < len) {
                        j += 2;
                        continue;
                    }
                    if (matchAt(data, j, delim)) {
                        j += 3;
                        state = kStateNormal;
                        break;
                    }
                    ++j;
                }
                setStyling(j - i, String);
                i = j;
                continue;
            }

            if (state == kStateBacktick) {
                int j = i;
                while (j < len) {
                    const char ch = data.at(j);
                    ++j;
                    if (ch == '`') {
                        state = kStateNormal;
                        break;
                    }
                }
                setStyling(j - i, String);
                i = j;
                continue;
            }

            if (state == kStateLuaLongStr) {
                int close = data.indexOf("]]", i);
                if (close < 0) {
                    setStyling(len - i, String);
                    i = len;
                } else {
                    const int span = close + 2 - i;
                    setStyling(span, String);
                    i += span;
                    state = kStateNormal;
                }
                continue;
            }

            if (state >= kStateRustRawBase && state <= kStateRustRawMax) {
                const int hashes = state - kStateRustRawBase;
                QByteArray closePat = "\"" + QByteArray(hashes, '#');
                int close = data.indexOf(closePat, i);
                if (close < 0) {
                    setStyling(len - i, String);
                    i = len;
                } else {
                    const int span = close + closePat.size() - i;
                    setStyling(span, String);
                    i += span;
                    state = kStateNormal;
                }
                continue;
            }

            // ---------------- Stato normale ----------------
            const unsigned char c = static_cast<unsigned char>(data.at(i));

            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                int j = i + 1;
                while (j < len) {
                    const unsigned char w = static_cast<unsigned char>(data.at(j));
                    if (w == ' ' || w == '\t' || w == '\r' || w == '\n')
                        ++j;
                    else
                        break;
                }
                setStyling(j - i, Default);
                i = j;
                continue;
            }

            // Inizio commento a blocco (controllare PRIMA del commento di riga: es. Lua --[[ vs --!)
            if (matchAt(data, i, m_blockStart)) {
                state = 1;
                int j = i + m_blockStart.size();
                while (j < len) {
                    if (m_nestedComments && matchAt(data, j, m_blockStart) && state < kStateCommentMax) {
                        ++state;
                        j += m_blockStart.size();
                        continue;
                    }
                    if (matchAt(data, j, m_blockEnd)) {
                        --state;
                        j += m_blockEnd.size();
                        if (state == kStateNormal)
                            break;
                        continue;
                    }
                    ++j;
                }
                setStyling(j - i, Comment);
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // Commento di riga
            if (matchAt(data, i, m_lineComment) || matchAt(data, i, m_altLineComment)) {
                int nl = data.indexOf('\n', i);
                const int span = (nl < 0 ? len : nl) - i;
                setStyling(span, Comment);
                i += span;
                continue;
            }

            // PHP tag <?php / ?>
            if (m_isPhp && (matchAt(data, i, "<?php") || matchAt(data, i, "<?=") || matchAt(data, i, "?>"))) {
                const int span = matchAt(data, i, "<?php") ? 5 : (matchAt(data, i, "<?=") ? 3 : 2);
                setStyling(span, Attribute);
                i += span;
                atLineCodeStart = false;
                continue;
            }

            // TOML / INI intestazione sezione [section] o [[array]]
            if (m_isTomlIni && atLineCodeStart && c == '[') {
                int j = i + 1;
                while (j < len && data.at(j) != '\n' && data.at(j) != '\r') {
                    ++j;
                    if (data.at(j - 1) == ']' && (j >= len || data.at(j) != ']'))
                        break;
                }
                setStyling(j - i, Attribute);
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // TOML / INI chiave = valore
            if (m_isTomlIni && atLineCodeStart && (isIdentStart(c) || c == '-')) {
                int j = i + 1;
                while (j < len && (isIdentCont(static_cast<unsigned char>(data.at(j))) ||
                                   data.at(j) == '-' || data.at(j) == '.'))
                    ++j;
                int k = j;
                while (k < len && (data.at(k) == ' ' || data.at(k) == '\t'))
                    ++k;
                if (k < len && data.at(k) == '=') {
                    setStyling(j - i, Keyword);
                    i = j;
                    atLineCodeStart = false;
                    continue;
                }
            }

            // Makefile target:
            if (m_isMakefile && atLineCodeStart && (isIdentStart(c) || c == '.' || c == '-')) {
                int j = i + 1;
                while (j < len && (isIdentCont(static_cast<unsigned char>(data.at(j))) ||
                                   data.at(j) == '.' || data.at(j) == '-' || data.at(j) == '/'))
                    ++j;
                int k = j;
                while (k < len && (data.at(k) == ' ' || data.at(k) == '\t'))
                    ++k;
                if (k < len && data.at(k) == ':' && (k + 1 >= len || data.at(k + 1) != '=')) {
                    const QByteArray word = data.mid(i, j - i);
                    setStyling(j - i, m_keywords.contains(word) ? Keyword : Function);
                    i = j;
                    atLineCodeStart = false;
                    continue;
                }
            }

            // Assembly direttiva .text/.global/.section o registro %rax
            if (m_isAssembly && c == '.' && i + 1 < len && isIdentStart(static_cast<unsigned char>(data.at(i + 1)))) {
                int j = i + 2;
                while (j < len && isIdentCont(static_cast<unsigned char>(data.at(j))))
                    ++j;
                setStyling(j - i, Attribute);
                i = j;
                atLineCodeStart = false;
                continue;
            }
            if (m_isAssembly && c == '%' && i + 1 < len && isIdentStart(static_cast<unsigned char>(data.at(i + 1)))) {
                int j = i + 2;
                while (j < len && isIdentCont(static_cast<unsigned char>(data.at(j))))
                    ++j;
                setStyling(j - i, Type);
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // Variabili $var / $(VAR) / ${VAR} in PHP, Perl, PowerShell, Makefile, Dockerfile
            if (m_hasDollarVars && c == '$') {
                int j = i + 1;
                if (j < len && (data.at(j) == '(' || data.at(j) == '{')) {
                    const char closeCh = (data.at(j) == '(') ? ')' : '}';
                    ++j;
                    while (j < len && data.at(j) != closeCh && data.at(j) != '\n')
                        ++j;
                    if (j < len && data.at(j) == closeCh)
                        ++j;
                } else if (j < len && (isIdentStart(static_cast<unsigned char>(data.at(j))) ||
                                       data.at(j) == '@' || data.at(j) == '<' || data.at(j) == '^' || data.at(j) == '*')) {
                    ++j;
                    while (j < len && isIdentCont(static_cast<unsigned char>(data.at(j))))
                        ++j;
                }
                if (j > i + 1) {
                    setStyling(j - i, Type);
                    i = j;
                    atLineCodeStart = false;
                    continue;
                }
            }

            // Attributo Rust #[...] / #![...] o decoratore/annotazione @...
            if ((m_isRust && c == '#' && i + 1 < len && (data.at(i + 1) == '[' || data.at(i + 1) == '!')) ||
                (c == '@' && i + 1 < len && isIdentStart(static_cast<unsigned char>(data.at(i + 1))))) {
                int j = i + 1;
                if (c == '#') {
                    while (j < len && data.at(j) != ']' && data.at(j) != '\n')
                        ++j;
                    if (j < len && data.at(j) == ']')
                        ++j;
                } else {
                    while (j < len && (isIdentCont(static_cast<unsigned char>(data.at(j))) || data.at(j) == '.'))
                        ++j;
                }
                setStyling(j - i, Attribute);
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // Stringa raw Rust r#"..."# (anche multiriga!)
            if (m_supportsRawStrings && c == 'r') {
                int j = i + 1;
                int hashes = 0;
                while (j < len && data.at(j) == '#' && hashes < 7) {
                    ++hashes;
                    ++j;
                }
                if (j < len && data.at(j) == '"') {
                    ++j;
                    const QByteArray closePat = "\"" + QByteArray(hashes, '#');
                    const int close = data.indexOf(closePat, j);
                    if (close < 0) {
                        setStyling(len - i, String);
                        state = kStateRustRawBase + hashes;
                        i = len;
                    } else {
                        const int span = close + closePat.size() - i;
                        setStyling(span, String);
                        i += span;
                    }
                    atLineCodeStart = false;
                    continue;
                }
            }

            // Lua stringa multiriga [[...]]
            if (m_isLua && matchAt(data, i, "[[")) {
                const int close = data.indexOf("]]", i + 2);
                if (close < 0) {
                    setStyling(len - i, String);
                    state = kStateLuaLongStr;
                    i = len;
                } else {
                    const int span = close + 2 - i;
                    setStyling(span, String);
                    i += span;
                }
                atLineCodeStart = false;
                continue;
            }

            // Stringhe triple """...""" o '''...''' (multiriga!)
            if (m_supportsTripleQuotes && (matchAt(data, i, "\"\"\"") || matchAt(data, i, "'''"))) {
                const bool isDbl = (c == '"');
                const QByteArray delim = isDbl ? QByteArrayLiteral("\"\"\"") : QByteArrayLiteral("'''");
                int j = i + 3;
                bool closed = false;
                while (j < len) {
                    if (data.at(j) == '\\' && j + 1 < len) {
                        j += 2;
                        continue;
                    }
                    if (matchAt(data, j, delim)) {
                        j += 3;
                        closed = true;
                        break;
                    }
                    ++j;
                }
                setStyling(j - i, String);
                if (!closed)
                    state = isDbl ? kStateTripleDouble : kStateTripleSingle;
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // Backtick string multiriga `...` (Go, JS, TS)
            if (m_supportsBacktick && c == '`') {
                int j = i + 1;
                bool closed = false;
                while (j < len) {
                    const char ch = data.at(j);
                    ++j;
                    if (ch == '`') {
                        closed = true;
                        break;
                    }
                }
                setStyling(j - i, String);
                if (!closed)
                    state = kStateBacktick;
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // Stringhe "..." o '...' su singola riga
            if (c == '"' || (c == '\'' && !m_isRust)) {
                int j = i + 1;
                while (j < len) {
                    const char ch = data.at(j);
                    if (ch == '\\' && j + 1 < len) {
                        j += 2;
                        continue;
                    }
                    ++j;
                    if (static_cast<unsigned char>(ch) == c || ch == '\n')
                        break;
                }
                setStyling(j - i, String);
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // Rust char 'a' / 'è' / '\u{00E8}' vs lifetime 'a (N13: consuma uno scalare UTF-8 completo o escape Rust)
            if (m_isRust && c == '\'') {
                int j = i + 1;
                bool validCharBody = false;
                if (j < len && data.at(j) == '\\') {
                    ++j;
                    if (j < len && data.at(j) != '\n') {
                        const char esc = data.at(j);
                        if (esc == 'x' && j + 2 < len) {
                            j += 3;
                            validCharBody = true;
                        } else if (esc == 'u' && j + 1 < len && data.at(j + 1) == '{') {
                            int k = j + 2;
                            while (k < len && k - j <= 10 && data.at(k) != '}' && data.at(k) != '\n')
                                ++k;
                            if (k < len && data.at(k) == '}') {
                                j = k + 1;
                                validCharBody = true;
                            }
                        } else {
                            ++j;
                            validCharBody = true;
                        }
                    }
                } else if (j < len && data.at(j) != '\'' && data.at(j) != '\n') {
                    const unsigned char lead = static_cast<unsigned char>(data.at(j));
                    int seqLen = 1;
                    if ((lead & 0xE0) == 0xC0)
                        seqLen = 2;
                    else if ((lead & 0xF0) == 0xE0)
                        seqLen = 3;
                    else if ((lead & 0xF8) == 0xF0)
                        seqLen = 4;
                    if (j + seqLen <= len) {
                        bool okUtf8 = true;
                        for (int k = 1; k < seqLen; ++k) {
                            if ((static_cast<unsigned char>(data.at(j + k)) & 0xC0) != 0x80) {
                                okUtf8 = false;
                                break;
                            }
                        }
                        if (okUtf8) {
                            j += seqLen;
                            validCharBody = true;
                        }
                    }
                }
                if (validCharBody && j < len && data.at(j) == '\'') {
                    ++j;
                    setStyling(j - i, String);
                    i = j;
                    atLineCodeStart = false;
                    continue;
                }
                j = i + 1;
                while (j < len && isIdentCont(static_cast<unsigned char>(data.at(j))))
                    ++j;
                setStyling(j - i, Attribute);
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // Numeri (decimali, hex, binari, ottali, float)
            if (c >= '0' && c <= '9') {
                int j = i + 1;
                while (j < len) {
                    const unsigned char ch = static_cast<unsigned char>(data.at(j));
                    if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F') ||
                        ch == 'x' || ch == 'X' || ch == 'b' || ch == 'o' || ch == '_' || ch == '.')
                        ++j;
                    else
                        break;
                }
                setStyling(j - i, Number);
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // Identificatori, parole chiave, tipi, macro Rust, etichette Assembly, funzioni
            if (isIdentStart(c)) {
                int j = i + 1;
                while (j < len && (isIdentCont(static_cast<unsigned char>(data.at(j))) ||
                                   (m_hasDollarVars && data.at(j) == '-')))
                    ++j;
                const QByteArray rawWord = QByteArray::fromRawData(data.constData() + i, j - i);
                const QByteArray lookup = m_caseInsensitive ? rawWord.toLower() : rawWord;
                int style = Default;

                if (m_isRust && j < len && data.at(j) == '!') {
                    ++j;
                    style = Attribute;
                } else if (m_isAssembly && atLineCodeStart && j < len && data.at(j) == ':') {
                    style = Function;
                } else if (m_keywords.contains(lookup)) {
                    style = Keyword;
                } else if (m_types.contains(lookup)) {
                    style = Type;
                } else {
                    int k = j;
                    while (k < len && data.at(k) == ' ')
                        ++k;
                    if (k < len && data.at(k) == '(')
                        style = Function;
                }
                setStyling(j - i, style);
                i = j;
                atLineCodeStart = false;
                continue;
            }

            // Operatori e punteggiatura
            if (std::strchr("+-*/%=!<>&|^~?:;,.()[]{}", c) != nullptr) {
                setStyling(1, Operator);
                ++i;
                atLineCodeStart = false;
                continue;
            }

            setStyling(1, Default);
            ++i;
            atLineCodeStart = false;
        }

        editor()->SendScintilla(QsciScintillaBase::SCI_SETLINESTATE, line, state);
    }

    if (m_lineBuf.capacity() > 65536) {
        m_lineBuf.clear();
        m_lineBuf.squeeze();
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
    if (h == QLatin1String("javascript") || h == QLatin1String("js"))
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

    // Rust, Go, TypeScript, Java, Kotlin, C#, PHP, Lua, Perl, R, Swift, Dart,
    // Scala, Haskell, Assembly, TOML, INI, Makefile, Dockerfile, PowerShell e JSON utente.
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
        tex->setFont(font, QsciLexerTeX::Text);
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
        py->setColor(p.synString, QsciLexerPython::TripleSingleQuotedFString);
        py->setColor(p.synString, QsciLexerPython::TripleDoubleQuotedFString);
        py->setColor(p.synKeyword, QsciLexerPython::Keyword);
        py->setFont(bold, QsciLexerPython::Keyword);
        py->setColor(p.synType, QsciLexerPython::ClassName);
        py->setColor(p.synType, QsciLexerPython::HighlightedIdentifier);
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
        sh->setFont(italic, QsciLexerBash::Comment);
        sh->setColor(p.synNumber, QsciLexerBash::Number);
        sh->setColor(p.synKeyword, QsciLexerBash::Keyword);
        sh->setFont(bold, QsciLexerBash::Keyword);
        sh->setColor(p.synString, QsciLexerBash::DoubleQuotedString);
        sh->setColor(p.synString, QsciLexerBash::SingleQuotedString);
        sh->setColor(p.synType, QsciLexerBash::Scalar);
        sh->setColor(p.synOperator, QsciLexerBash::Operator);
    } else if (auto *cm = qobject_cast<QsciLexerCMake *>(lexer)) {
        cm->setColor(p.synComment, QsciLexerCMake::Comment);
        cm->setFont(italic, QsciLexerCMake::Comment);
        cm->setColor(p.synString, QsciLexerCMake::String);
        cm->setColor(p.synFunction, QsciLexerCMake::Function);
        cm->setColor(p.synType, QsciLexerCMake::Variable);
        cm->setColor(p.synKeyword, QsciLexerCMake::KeywordSet3);
        cm->setFont(bold, QsciLexerCMake::KeywordSet3);
    } else if (auto *ym = qobject_cast<QsciLexerYAML *>(lexer)) {
        ym->setColor(p.synComment, QsciLexerYAML::Comment);
        ym->setFont(italic, QsciLexerYAML::Comment);
        ym->setColor(p.synKeyword, QsciLexerYAML::Identifier);
        ym->setFont(bold, QsciLexerYAML::Identifier);
        ym->setColor(p.synType, QsciLexerYAML::Keyword);
        ym->setColor(p.synNumber, QsciLexerYAML::Number);
        ym->setColor(p.synString, QsciLexerYAML::TextBlockMarker);
    } else if (auto *rb = qobject_cast<QsciLexerRuby *>(lexer)) {
        rb->setColor(p.synComment, QsciLexerRuby::Comment);
        rb->setFont(italic, QsciLexerRuby::Comment);
        rb->setColor(p.synNumber, QsciLexerRuby::Number);
        rb->setColor(p.synKeyword, QsciLexerRuby::Keyword);
        rb->setFont(bold, QsciLexerRuby::Keyword);
        rb->setColor(p.synString, QsciLexerRuby::DoubleQuotedString);
        rb->setColor(p.synString, QsciLexerRuby::SingleQuotedString);
        rb->setColor(p.synType, QsciLexerRuby::ClassName);
        rb->setColor(p.synFunction, QsciLexerRuby::FunctionMethodName);
        rb->setColor(p.synPreproc, QsciLexerRuby::Symbol);
    } else if (auto *sql = qobject_cast<QsciLexerSQL *>(lexer)) {
        sql->setColor(p.synComment, QsciLexerSQL::Comment);
        sql->setColor(p.synComment, QsciLexerSQL::CommentLine);
        sql->setFont(italic, QsciLexerSQL::Comment);
        sql->setFont(italic, QsciLexerSQL::CommentLine);
        sql->setColor(p.synNumber, QsciLexerSQL::Number);
        sql->setColor(p.synKeyword, QsciLexerSQL::Keyword);
        sql->setFont(bold, QsciLexerSQL::Keyword);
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
        html->setFont(bold, QsciLexerHTML::Tag);
        html->setColor(p.synType, QsciLexerHTML::Attribute);
        html->setColor(p.synString, QsciLexerHTML::HTMLDoubleQuotedString);
        html->setColor(p.synString, QsciLexerHTML::HTMLSingleQuotedString);
        html->setColor(p.synComment, QsciLexerHTML::HTMLComment);
        html->setFont(italic, QsciLexerHTML::HTMLComment);
    } else if (auto *css = qobject_cast<QsciLexerCSS *>(lexer)) {
        css->setColor(p.synKeyword, QsciLexerCSS::Tag);
        css->setColor(p.synType, QsciLexerCSS::ClassSelector);
        css->setColor(p.synFunction, QsciLexerCSS::CSS1Property);
        css->setColor(p.synFunction, QsciLexerCSS::CSS2Property);
        css->setColor(p.synFunction, QsciLexerCSS::CSS3Property);
        css->setColor(p.synNumber, QsciLexerCSS::Value);
        css->setColor(p.synComment, QsciLexerCSS::Comment);
        css->setFont(italic, QsciLexerCSS::Comment);
    }
}

QString highlightToHtml(const QString &code,
                        const QString &langHint,
                        const ThemePalette &p,
                        const QVector<LanguageProfile> &profiles)
{
    auto esc = [](const QString &s) {
        QString out;
        out.reserve(s.size() + 16);
        for (QChar ch : s) {
            if (ch == '&')
                out += QLatin1String("&amp;");
            else if (ch == '<')
                out += QLatin1String("&lt;");
            else if (ch == '>')
                out += QLatin1String("&gt;");
            else
                out += ch;
        }
        return out;
    };

    const QString hint = langHint.trimmed().toLower();
    if (hint.isEmpty() || hint == QLatin1String("text") || hint == QLatin1String("plain") ||
        hint == QLatin1String("txt")) {
        return esc(code);
    }

    static const QHash<QString, QString> aliases{
        {QStringLiteral("py"), QStringLiteral("python")},
        {QStringLiteral("python3"), QStringLiteral("python")},
        {QStringLiteral("rs"), QStringLiteral("rust")},
        {QStringLiteral("c++"), QStringLiteral("cpp")},
        {QStringLiteral("cxx"), QStringLiteral("cpp")},
        {QStringLiteral("cc"), QStringLiteral("cpp")},
        {QStringLiteral("h"), QStringLiteral("c")},
        {QStringLiteral("hpp"), QStringLiteral("cpp")},
        {QStringLiteral("golang"), QStringLiteral("go")},
        {QStringLiteral("js"), QStringLiteral("javascript")},
        {QStringLiteral("jsx"), QStringLiteral("javascript")},
        {QStringLiteral("ts"), QStringLiteral("typescript")},
        {QStringLiteral("tsx"), QStringLiteral("typescript")},
        {QStringLiteral("sh"), QStringLiteral("bash")},
        {QStringLiteral("shell"), QStringLiteral("bash")},
        {QStringLiteral("zsh"), QStringLiteral("bash")},
        {QStringLiteral("cs"), QStringLiteral("csharp")},
        {QStringLiteral("c#"), QStringLiteral("csharp")},
        {QStringLiteral("rb"), QStringLiteral("ruby")},
        {QStringLiteral("yml"), QStringLiteral("yaml")},
        {QStringLiteral("tex"), QStringLiteral("latex")},
        {QStringLiteral("md"), QStringLiteral("markdown")},
        {QStringLiteral("kt"), QStringLiteral("kotlin")},
        {QStringLiteral("hs"), QStringLiteral("haskell")},
        {QStringLiteral("pl"), QStringLiteral("perl")},
        {QStringLiteral("ps1"), QStringLiteral("powershell")},
        {QStringLiteral("asm"), QStringLiteral("assembly")},
        {QStringLiteral("make"), QStringLiteral("makefile")},
        {QStringLiteral("docker"), QStringLiteral("dockerfile")},
    };
    const QString resolved = aliases.value(hint, hint);

    const LanguageProfile *prof = nullptr;
    for (const LanguageProfile &lp : profiles) {
        if (lp.id.compare(resolved, Qt::CaseInsensitive) == 0 ||
            lp.highlight.compare(resolved, Qt::CaseInsensitive) == 0 ||
            lp.label.compare(resolved, Qt::CaseInsensitive) == 0) {
            prof = &lp;
            break;
        }
    }
    if (!prof)
        return esc(code);

    QSet<QString> keywords;
    QSet<QString> types;
    const bool ci = prof->caseInsensitiveKeywords;
    for (const QString &k : prof->keywords)
        keywords.insert(ci ? k.toLower() : k);
    for (const QString &t : prof->types)
        types.insert(ci ? t.toLower() : t);
    // Aggiunge parole chiave essenziali per linguaggi che usano lexer QScintilla nativi (senza prof->keywords popolati)
    if (keywords.isEmpty()) {
        if (prof->id == QLatin1String("c") || prof->id == QLatin1String("cpp")) {
            for (const char *w : {"if", "else", "for", "while", "do", "switch", "case", "break", "continue", "return",
                                  "struct", "class", "enum", "union", "const", "static", "extern", "inline", "virtual",
                                  "override", "template", "typename", "namespace", "using", "auto", "public", "private",
                                  "protected", "new", "delete", "try", "catch", "throw", "sizeof", "nullptr", "true",
                                  "false", "include", "define"})
                keywords.insert(QLatin1String(w));
            for (const char *w : {"void", "int", "char", "short", "long", "float", "double", "bool", "size_t",
                                  "uint8_t", "uint32_t", "uint64_t", "int32_t", "int64_t", "std", "string", "vector"})
                types.insert(QLatin1String(w));
        } else if (prof->id == QLatin1String("python")) {
            for (const char *w : {"def", "class", "if", "elif", "else", "for", "while", "in", "not", "and", "or",
                                  "return", "yield", "import", "from", "as", "try", "except", "finally", "with",
                                  "pass", "break", "continue", "lambda", "async", "await", "True", "False", "None",
                                  "raise", "assert", "del", "global", "nonlocal", "match", "case"})
                keywords.insert(QLatin1String(w));
            for (const char *w : {"int", "str", "float", "bool", "list", "dict", "set", "tuple", "bytes", "object"})
                types.insert(QLatin1String(w));
        } else if (prof->id == QLatin1String("javascript") || prof->id == QLatin1String("typescript")) {
            for (const char *w : {"function", "const", "let", "var", "if", "else", "for", "while", "return", "class",
                                  "extends", "new", "import", "export", "from", "default", "async", "await", "try",
                                  "catch", "finally", "throw", "switch", "case", "break", "continue", "true", "false",
                                  "null", "undefined", "interface", "type", "enum", "implements", "public", "private"})
                keywords.insert(QLatin1String(w));
        } else if (prof->id == QLatin1String("bash")) {
            for (const char *w : {"if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done", "case",
                                  "esac", "in", "function", "local", "export", "return", "exit", "echo", "set"})
                keywords.insert(QLatin1String(w));
        }
    }

    const QString lineC = prof->lineComment.isEmpty() ? QStringLiteral("//") : prof->lineComment;
    const QString blkS = prof->blockCommentStart;
    const QString blkE = prof->blockCommentEnd;
    const bool isLatex = prof->isLatex;

    const QString colKw = p.synKeyword.name();
    const QString colType = p.synType.name();
    const QString colStr = p.synString.name();
    const QString colCom = p.synComment.name();
    const QString colNum = p.synNumber.name();
    const QString colFn = p.synFunction.name();
    const QString colPre = p.synPreproc.name();

    auto wrap = [](const QString &text, const QString &color, bool bold = false, bool italic = false) {
        QString s = QStringLiteral("<span style=\"color:%1").arg(color);
        if (bold)
            s += QLatin1String(";font-weight:600");
        if (italic)
            s += QLatin1String(";font-style:italic");
        s += QLatin1String("\">") + text + QLatin1String("</span>");
        return s;
    };

    QString out;
    out.reserve(code.size() * 2);
    const int n = code.size();
    int i = 0;

    while (i < n) {
        // Commento a blocco
        if (!blkS.isEmpty() && !blkE.isEmpty() && code.mid(i, blkS.size()) == blkS) {
            int j = i + blkS.size();
            int depth = 1;
            while (j < n && depth > 0) {
                if (prof->nestedBlockComments && code.mid(j, blkS.size()) == blkS) {
                    ++depth;
                    j += blkS.size();
                } else if (code.mid(j, blkE.size()) == blkE) {
                    --depth;
                    j += blkE.size();
                } else {
                    ++j;
                }
            }
            out += wrap(esc(code.mid(i, j - i)), colCom, false, true);
            i = j;
            continue;
        }
        // Commento di riga
        if (!lineC.isEmpty() && code.mid(i, lineC.size()) == lineC) {
            int j = code.indexOf('\n', i);
            if (j < 0)
                j = n;
            out += wrap(esc(code.mid(i, j - i)), colCom, false, true);
            i = j;
            continue;
        }
        const QChar ch = code.at(i);
        // Comandi LaTeX (\cmd)
        if (isLatex && ch == '\\' && i + 1 < n && code.at(i + 1).isLetter()) {
            int j = i + 1;
            while (j < n && code.at(j).isLetter())
                ++j;
            out += wrap(esc(code.mid(i, j - i)), p.synLatexCmd.name(), true);
            i = j;
            continue;
        }
        // Preprocessor C/C++ (#include) o decoratore (@decorator)
        if ((ch == '#' && (prof->id == QLatin1String("c") || prof->id == QLatin1String("cpp"))) ||
            (ch == '@' && i + 1 < n && (code.at(i + 1).isLetter() || code.at(i + 1) == '_'))) {
            int j = i + 1;
            while (j < n && (code.at(j).isLetterOrNumber() || code.at(j) == '_'))
                ++j;
            out += wrap(esc(code.mid(i, j - i)), colPre);
            i = j;
            continue;
        }
        // Stringhe "..." / '...' / `...`
        if (ch == '"' || ch == '\'' || (ch == '`' && prof->supportsBacktickStrings)) {
            const bool triple = (ch != '`') && i + 2 < n && code.at(i + 1) == ch && code.at(i + 2) == ch;
            int j = i + (triple ? 3 : 1);
            while (j < n) {
                if (triple) {
                    if (j + 2 < n && code.at(j) == ch && code.at(j + 1) == ch && code.at(j + 2) == ch) {
                        j += 3;
                        break;
                    }
                    ++j;
                } else {
                    if (code.at(j) == '\\' && j + 1 < n) {
                        j += 2;
                        continue;
                    }
                    if (code.at(j) == ch || (ch != '`' && code.at(j) == '\n')) {
                        if (code.at(j) == ch)
                            ++j;
                        break;
                    }
                    ++j;
                }
            }
            out += wrap(esc(code.mid(i, j - i)), colStr);
            i = j;
            continue;
        }
        // Numeri
        if (ch.isDigit() && (i == 0 || !(code.at(i - 1).isLetterOrNumber() || code.at(i - 1) == '_'))) {
            int j = i + 1;
            while (j < n && (code.at(j).isLetterOrNumber() || code.at(j) == '.' || code.at(j) == '_'))
                ++j;
            out += wrap(esc(code.mid(i, j - i)), colNum);
            i = j;
            continue;
        }
        // Identificatori -> keyword / type / function
        if (ch.isLetter() || ch == '_') {
            int j = i + 1;
            while (j < n && (code.at(j).isLetterOrNumber() || code.at(j) == '_'))
                ++j;
            const QString word = code.mid(i, j - i);
            const QString key = ci ? word.toLower() : word;
            if (keywords.contains(key)) {
                out += wrap(esc(word), colKw, true);
            } else if (types.contains(key)) {
                out += wrap(esc(word), colType);
            } else {
                int k = j;
                while (k < n && code.at(k) == ' ')
                    ++k;
                if (k < n && code.at(k) == '(')
                    out += wrap(esc(word), colFn);
                else
                    out += esc(word);
            }
            i = j;
            continue;
        }
        // Altri caratteri
        if (ch == '&')
            out += QLatin1String("&amp;");
        else if (ch == '<')
            out += QLatin1String("&lt;");
        else if (ch == '>')
            out += QLatin1String("&gt;");
        else
            out += ch;
        ++i;
    }
    return out;
}

} // namespace CodeLexer
