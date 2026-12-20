#include "AutoIndent.h"

#include <QRegularExpression>
#include <QSet>

#include <optional>

namespace AutoIndent {

namespace {

bool isVoidHtmlTag(const QString &tagLower)
{
    static const QSet<QString> kVoid{
        QStringLiteral("area"),   QStringLiteral("base"),  QStringLiteral("br"),    QStringLiteral("col"),
        QStringLiteral("embed"),  QStringLiteral("hr"),    QStringLiteral("img"),   QStringLiteral("input"),
        QStringLiteral("link"),   QStringLiteral("meta"),  QStringLiteral("param"), QStringLiteral("source"),
        QStringLiteral("track"),  QStringLiteral("wbr"),
    };
    return kVoid.contains(tagLower);
}

// Restituisce il nome del tag di apertura se la riga termina con un tag <tag...> aperto e non chiuso sulla stessa riga.
QString trailingOpenHtmlXmlTag(const QString &cleanTrimmed)
{
    if (!cleanTrimmed.endsWith('>'))
        return {};
    static const QRegularExpression openRe(QStringLiteral("<([A-Za-z][A-Za-z0-9:_-]*)(?:\\s[^<>]*)?>$"));
    const auto m = openRe.match(cleanTrimmed);
    if (!m.hasMatch())
        return {};
    const QString full = m.captured(0);
    if (full.endsWith(QLatin1String("/>")))
        return {};
    const QString tag = m.captured(1);
    if (isVoidHtmlTag(tag.toLower()))
        return {};
    // Controlla che non ci sia già </tag> nella stessa porzione (es. <div>x</div>)
    // (se la riga termina con <tag>, ovviamente non finisce con </tag>)
    return tag;
}

bool hasUnclosedLatexBegin(const QString &cleanTrimmed)
{
    static const QRegularExpression beginRe(QStringLiteral("\\\\begin\\{([^}]+)\\}"));
    static const QRegularExpression endRe(QStringLiteral("\\\\end\\{([^}]+)\\}"));
    int balance = 0;
    for (auto it = beginRe.globalMatch(cleanTrimmed); it.hasNext(); it.next())
        ++balance;
    for (auto it = endRe.globalMatch(cleanTrimmed); it.hasNext(); it.next())
        --balance;
    return balance > 0;
}

bool lineAlreadyClosedSingleLineBlock(const QString &cleanTrimmed, const LanguageProfile &profile)
{
    // Es. "if x; then echo 1; fi" oppure "def f; 1; end" sulla stessa riga
    for (const QString &kw : profile.indent.decreaseOnKeywords) {
        if (kw == QLatin1String("else") || kw == QLatin1String("elif") || kw == QLatin1String("elsif") ||
            kw == QLatin1String("elseif") || kw == QLatin1String("except") || kw == QLatin1String("finally") ||
            kw == QLatin1String("when") || kw == QLatin1String("rescue") || kw == QLatin1String("ensure"))
            continue;
        QRegularExpression endRe(QStringLiteral("\\b%1\\b\\s*$").arg(QRegularExpression::escape(kw)));
        if (endRe.match(cleanTrimmed).hasMatch())
            return true;
    }
    return false;
}

QChar matchingCloseFor(QChar open)
{
    switch (open.unicode()) {
    case '(': return ')';
    case '[': return ']';
    case '{': return '}';
    case '"': return '"';
    case '\'': return '\'';
    case '`': return '`';
    default: return {};
    }
}

bool isClosingChar(QChar ch)
{
    return ch == ')' || ch == ']' || ch == '}' || ch == '"' || ch == '\'' || ch == '`';
}

bool isQuoteChar(QChar ch)
{
    return ch == '"' || ch == '\'' || ch == '`';
}

QString firstWordOf(const QString &s)
{
    static const QRegularExpression re(QStringLiteral("^([A-Za-z_][A-Za-z0-9_]*)\\b"));
    const auto m = re.match(s);
    return m.hasMatch() ? m.captured(1) : QString();
}

// Trova l'indentazione del blocco di apertura corrispondente per una parola chiave di rientro
// (evita il doppio rientro dopo return/break/continue/raise/pass in Python e allinea Ruby/shell/Lua/LaTeX/HTML).
std::optional<QString> findMatchingOpenerIndent(const QStringList &prevLines,
                                                const QString &currentIndent,
                                                const QString &closingKw,
                                                const LanguageProfile &profile,
                                                const IndentStyle &style)
{
    if (prevLines.isEmpty())
        return std::nullopt;

    // 1) Linguaggi a blocchi con ':' (es. Python: else/elif/except/finally/case)
    if (profile.indent.increaseAfterChars.contains(QStringLiteral(":"))) {
        QSet<QString> openers;
        if (closingKw == QLatin1String("elif")) {
            openers = {QStringLiteral("if"), QStringLiteral("elif")};
        } else if (closingKw == QLatin1String("else")) {
            openers = {QStringLiteral("if"), QStringLiteral("elif"), QStringLiteral("for"),
                       QStringLiteral("while"), QStringLiteral("try"), QStringLiteral("except")};
        } else if (closingKw == QLatin1String("except") || closingKw == QLatin1String("finally")) {
            openers = {QStringLiteral("try"), QStringLiteral("except")};
        } else if (closingKw == QLatin1String("case")) {
            openers = {QStringLiteral("match"), QStringLiteral("case")};
        }
        if (openers.isEmpty())
            return std::nullopt;

        int ceilIndent = currentIndent.size();
        for (int i = prevLines.size() - 1; i >= 0; --i) {
            const QString clean = stripStringsAndComments(prevLines.at(i), profile);
            const QString trimmed = clean.trimmed();
            if (trimmed.isEmpty())
                continue;
            const QString lead = leadingWhitespace(prevLines.at(i));
            const int ind = lead.size();
            if (ind > ceilIndent)
                continue;
            ceilIndent = ind;
            const QString fw = firstWordOf(trimmed);
            if (openers.contains(fw)) {
                if (closingKw == QLatin1String("case") && fw == QLatin1String("match"))
                    return lead + indentUnit(style);
                return lead;
            }
            if (ind == 0)
                break;
        }
        return std::nullopt;
    }

    // 2) Linguaggi con parole chiave di blocco (shell, Ruby, Lua, CMake, Makefile)
    QSet<QString> blockClosers;
    for (const QString &kw : profile.indent.decreaseOnKeywords) {
        if (kw != QLatin1String("else") && kw != QLatin1String("elif") && kw != QLatin1String("elsif") &&
            kw != QLatin1String("elseif") && kw != QLatin1String("when") && kw != QLatin1String("rescue") &&
            kw != QLatin1String("ensure"))
            blockClosers.insert(kw);
    }

    int depth = 0;
    for (int i = prevLines.size() - 1; i >= 0; --i) {
        const QString clean = stripStringsAndComments(prevLines.at(i), profile);
        const QString trimmed = clean.trimmed();
        if (trimmed.isEmpty())
            continue;
        const QString fw = firstWordOf(trimmed);

        if (blockClosers.contains(fw)) {
            ++depth;
            continue;
        }

        // Se la riga apre E chiude un blocco intero sulla stessa riga (es. "if x; then echo 1; fi"), non cambia profondità
        if (lineAlreadyClosedSingleLineBlock(trimmed, profile))
            continue;

        // Verifica se la riga apre un blocco secondo i pattern del profilo (escludendo i soli mid-block else/elif/...)
        bool opensBlock = false;
        if (fw != QLatin1String("else") && fw != QLatin1String("elif") && fw != QLatin1String("elsif") &&
            fw != QLatin1String("elseif") && fw != QLatin1String("when") && fw != QLatin1String("rescue") &&
            fw != QLatin1String("ensure")) {
            for (const QString &pat : profile.indent.increaseAfterPatterns) {
                if (QRegularExpression(pat).match(trimmed).hasMatch()) {
                    opensBlock = true;
                    break;
                }
            }
        }
        if (opensBlock) {
            if (depth > 0) {
                --depth;
            } else {
                return leadingWhitespace(prevLines.at(i));
            }
        }
    }
    return std::nullopt;
}

} // namespace

QString indentUnit(const IndentStyle &style)
{
    if (style.useTabs)
        return QStringLiteral("\t");
    return QString(qBound(1, style.tabWidth, 16), QChar(' '));
}

QString leadingWhitespace(const QString &line)
{
    int i = 0;
    while (i < line.size() && (line.at(i) == ' ' || line.at(i) == '\t'))
        ++i;
    return line.left(i);
}

QString dedentOneLevel(const QString &indent, const IndentStyle &style)
{
    if (indent.isEmpty())
        return {};
    if (indent.endsWith('\t'))
        return indent.left(indent.size() - 1);
    const int step = qBound(1, style.tabWidth, 16);
    int spacesAtEnd = 0;
    for (int i = indent.size() - 1; i >= 0 && indent.at(i) == ' '; --i)
        ++spacesAtEnd;
    if (spacesAtEnd == 0)
        return indent.left(indent.size() - 1);
    const int rem = spacesAtEnd % step;
    const int removeCount = (rem > 0) ? rem : qMin(step, spacesAtEnd);
    return indent.left(indent.size() - removeCount);
}

QString stripStringsAndComments(const QString &line, const LanguageProfile &profile)
{
    const QString &lc = profile.lineComment;
    const QString &bs = profile.blockCommentStart;
    const QString &be = profile.blockCommentEnd;
    const bool isRust = (profile.id == QLatin1String("rust") || profile.highlight == QLatin1String("rust"));
    const bool isLatex = profile.isLatex;

    QString out;
    out.reserve(line.size());
    const int n = line.size();
    int i = 0;
    while (i < n) {
        // Commento di riga
        if (!lc.isEmpty() && i + lc.size() <= n && QStringView(line).mid(i, lc.size()) == lc) {
            // In LaTeX, \% è un carattere letterale, non un commento
            if (isLatex && lc == QLatin1String("%")) {
                int bsCount = 0;
                for (int k = i - 1; k >= 0 && line.at(k) == '\\'; --k)
                    ++bsCount;
                if ((bsCount % 2) == 1) {
                    out.append(line.at(i++));
                    continue;
                }
            }
            break; // resto della riga è commento
        }

        // Commento a blocco inline
        if (!bs.isEmpty() && i + bs.size() <= n && QStringView(line).mid(i, bs.size()) == bs) {
            const int endIdx = be.isEmpty() ? -1 : line.indexOf(be, i + bs.size());
            if (endIdx < 0)
                break; // commento continua sulla riga successiva
            out.append(' ');
            i = endIdx + be.size();
            continue;
        }

        const QChar c = line.at(i);

        // Stringhe "...", '...', `...` (tranne apostrofi LaTeX o lifetime Rust 'a)
        if (c == '"' || (c == '`' && profile.supportsBacktickStrings) || (c == '\'' && !isLatex)) {
            if (isRust && c == '\'') {
                // Distingui char 'x' / '\n' da lifetime 'a
                if (i + 2 < n && line.at(i + 1) != '\\' && line.at(i + 2) == '\'') {
                    out.append(QStringLiteral("   "));
                    i += 3;
                    continue;
                }
                if (i + 3 < n && line.at(i + 1) == '\\' && line.at(i + 3) == '\'') {
                    out.append(QStringLiteral("    "));
                    i += 4;
                    continue;
                }
                out.append(c);
                ++i;
                continue;
            }
            out.append(' ');
            ++i;
            while (i < n) {
                const QChar ch = line.at(i);
                if (c != '`' && ch == '\\' && i + 1 < n) {
                    i += 2;
                    continue;
                }
                ++i;
                if (ch == c)
                    break;
            }
            continue;
        }

        out.append(c);
        ++i;
    }
    return out;
}

NewlineEdit computeNewline(const QString &currentLine,
                           int cursorCol,
                           const LanguageProfile &profile,
                           const IndentStyle &style)
{
    NewlineEdit edit;
    cursorCol = qBound(0, cursorCol, currentLine.size());
    const QString before = currentLine.left(cursorCol);
    const QString after = currentLine.mid(cursorCol);
    const QString baseIndent = leadingWhitespace(currentLine);
    const QString unit = indentUnit(style);

    const QString cleanBefore = stripStringsAndComments(before, profile).trimmed();
    const QString afterTrim = after.trimmed();
    int afterLeadSpaces = 0;
    while (afterLeadSpaces < after.size() && (after.at(afterLeadSpaces) == ' ' || after.at(afterLeadSpaces) == '\t'))
        ++afterLeadSpaces;

    // 1. Invio tra parentesi/tag accoppiati: apre il blocco su 3 righe!
    const bool betweenBraces =
        (cleanBefore.endsWith('{') && afterTrim.startsWith('}')) ||
        (cleanBefore.endsWith('(') && afterTrim.startsWith(')')) ||
        (cleanBefore.endsWith('[') && afterTrim.startsWith(']'));
    bool betweenHtmlTags = false;
    if (profile.indent.htmlXmlTags) {
        const QString openTag = trailingOpenHtmlXmlTag(cleanBefore);
        if (!openTag.isEmpty() && afterTrim.startsWith(QStringLiteral("</") + openTag + '>'))
            betweenHtmlTags = true;
    }
    if (betweenBraces || betweenHtmlTags) {
        const QString innerIndent = baseIndent + unit;
        edit.insertText = QStringLiteral("\n") + innerIndent + QStringLiteral("\n") + baseIndent;
        edit.cursorOffset = 1 + innerIndent.size();
        edit.consumeRightChars = afterLeadSpaces;
        return edit;
    }

    // 2. Verifica se la riga prima del cursore apre un nuovo livello di indentazione
    bool shouldIncrease = false;

    // 2a. Caratteri di apertura da profilo ({, (, [, :)
    for (const QString &ch : profile.indent.increaseAfterChars) {
        if (!ch.isEmpty() && cleanBefore.endsWith(ch)) {
            shouldIncrease = true;
            break;
        }
    }

    // 2b. Pattern regex da profilo (then/do, def/class/do, function/repeat, ifeq, where, ecc.)
    if (!shouldIncrease && !cleanBefore.isEmpty() && !lineAlreadyClosedSingleLineBlock(cleanBefore, profile)) {
        for (const QString &pat : profile.indent.increaseAfterPatterns) {
            QRegularExpression re(pat);
            if (re.match(cleanBefore).hasMatch()) {
                shouldIncrease = true;
                break;
            }
        }
    }

    // 2c. Ambienti LaTeX \begin{...}
    if (!shouldIncrease && profile.indent.latexEnvs && hasUnclosedLatexBegin(cleanBefore))
        shouldIncrease = true;

    // 2d. Tag HTML/XML aperti
    if (!shouldIncrease && profile.indent.htmlXmlTags && !trailingOpenHtmlXmlTag(cleanBefore).isEmpty())
        shouldIncrease = true;

    if (shouldIncrease) {
        const QString nextIndent = baseIndent + unit;
        edit.insertText = QStringLiteral("\n") + nextIndent;
        edit.cursorOffset = edit.insertText.size();
        edit.consumeRightChars = afterLeadSpaces;
        return edit;
    }

    // 3. Rientro automatico dopo return/break/continue/pass/raise (Python e profili che li dichiarano)
    if (!baseIndent.isEmpty() && !profile.indent.dedentAfterKeywords.isEmpty() && !cleanBefore.isEmpty()) {
        static const QRegularExpression firstWordRe(QStringLiteral("^([A-Za-z_][A-Za-z0-9_]*)\\b"));
        const auto m = firstWordRe.match(cleanBefore);
        if (m.hasMatch() && profile.indent.dedentAfterKeywords.contains(m.captured(1))) {
            const QString nextIndent = dedentOneLevel(baseIndent, style);
            edit.insertText = QStringLiteral("\n") + nextIndent;
            edit.cursorOffset = edit.insertText.size();
            edit.consumeRightChars = afterLeadSpaces;
            return edit;
        }
    }

    // 4. Mantiene l'indentazione corrente (se il cursore era dentro l'indentazione iniziale, usa quella fino al cursore)
    const QString keepIndent = (cursorCol < baseIndent.size()) ? before : baseIndent;
    edit.insertText = QStringLiteral("\n") + keepIndent;
    edit.cursorOffset = edit.insertText.size();
    return edit;
}

DedentEdit computeElectricDedent(const QString &currentLine,
                                 int cursorCol,
                                 const QString &nextLine,
                                 const QString &typedChar,
                                 const LanguageProfile &profile,
                                 const IndentStyle &style,
                                 bool balancedBraceAhead,
                                 const QStringList &prevLines)
{
    DedentEdit out;
    if (typedChar.size() != 1)
        return out;
    cursorCol = qBound(0, cursorCol, currentLine.size());
    const QString before = currentLine.left(cursorCol);
    const QString after = currentLine.mid(cursorCol);
    const QString baseIndent = leadingWhitespace(currentLine);

    // 1. Caratteri di chiusura (}, ), ]) su riga con soli spazi/tab prima del cursore
    if (profile.indent.decreaseOnChars.contains(typedChar) && before == baseIndent) {
        const QString dedented = dedentOneLevel(baseIndent, style);
        // Se auto-close ha già inserito la stessa parentesi sulla riga successiva con indentazione esterna
        // e le parentesi del documento sono bilanciate, evita il duplicato scavalcando alla riga successiva!
        if (balancedBraceAhead && after.trimmed().isEmpty() &&
            nextLine.trimmed() == typedChar && leadingWhitespace(nextLine) == dedented) {
            out.kind = DedentEdit::SkipToNextLineEnd;
            return out;
        }
        if (dedented != baseIndent) {
            out.kind = DedentEdit::ReplaceLinePrefix;
            out.replaceStartCol = 0;
            out.replaceEndCol = cursorCol;
            out.replacement = dedented + typedChar;
            return out;
        }
        return out;
    }

    if (baseIndent.isEmpty())
        return out;

    const QString candidate = before + typedChar;
    const QString trimmedAfterIndent = candidate.mid(baseIndent.size());

    // 2. LaTeX \end{...} (attivato quando si digita '}')
    if (profile.indent.latexEnvs && typedChar == QLatin1String("}")) {
        static const QRegularExpression latexEndRe(QStringLiteral("^\\\\end\\{([^}]+)\\}$"));
        const auto m = latexEndRe.match(trimmedAfterIndent);
        if (m.hasMatch()) {
            QString targetIndent = dedentOneLevel(baseIndent, style);
            if (!prevLines.isEmpty()) {
                const QString env = m.captured(1);
                const QString openTok = QStringLiteral("\\begin{") + env + '}';
                const QString closeTok = QStringLiteral("\\end{") + env + '}';
                int depth = 0;
                for (int i = prevLines.size() - 1; i >= 0; --i) {
                    const QString c = stripStringsAndComments(prevLines.at(i), profile);
                    if (c.contains(closeTok) && !c.contains(openTok))
                        ++depth;
                    else if (c.contains(openTok) && !c.contains(closeTok)) {
                        if (depth > 0) --depth;
                        else { targetIndent = leadingWhitespace(prevLines.at(i)); break; }
                    }
                }
            }
            if (targetIndent != baseIndent) {
                out.kind = DedentEdit::ReplaceLinePrefix;
                out.replaceStartCol = 0;
                out.replaceEndCol = cursorCol;
                out.replacement = targetIndent + trimmedAfterIndent;
                return out;
            }
        }
    }

    // 3. Tag di chiusura HTML/XML </tag> (attivato quando si digita '>')
    if (profile.indent.htmlXmlTags && typedChar == QLatin1String(">")) {
        static const QRegularExpression closeTagRe(QStringLiteral("^</([A-Za-z][A-Za-z0-9:_-]*)>$"));
        const auto m = closeTagRe.match(trimmedAfterIndent);
        if (m.hasMatch()) {
            QString targetIndent = dedentOneLevel(baseIndent, style);
            if (!prevLines.isEmpty()) {
                const QString tag = m.captured(1);
                int depth = 0;
                for (int i = prevLines.size() - 1; i >= 0; --i) {
                    const QString c = stripStringsAndComments(prevLines.at(i), profile).trimmed();
                    if (c.contains(QStringLiteral("</") + tag + '>') && trailingOpenHtmlXmlTag(c) != tag)
                        ++depth;
                    else if (trailingOpenHtmlXmlTag(c) == tag) {
                        if (depth > 0) --depth;
                        else { targetIndent = leadingWhitespace(prevLines.at(i)); break; }
                    }
                }
            }
            if (targetIndent != baseIndent) {
                out.kind = DedentEdit::ReplaceLinePrefix;
                out.replaceStartCol = 0;
                out.replaceEndCol = cursorCol;
                out.replacement = targetIndent + trimmedAfterIndent;
                return out;
            }
        }
    }

    // 4. Parole chiave di rientro (else, elif, except, finally, fi, done, esac, end, elsif, when, rescue, ensure, endif...)
    // N11 (c4.sh): dedenta SOLO quando un delimitatore di confine parola conferma la parola completa
    // (mai a metà parola: "find ." o "done_x=1" NON devono mai saltare a colonna 0!).
    if (!profile.indent.decreaseOnKeywords.isEmpty() && after.trimmed().isEmpty() && typedChar.size() == 1) {
        const QChar tc = typedChar.at(0);
        const bool isWordBoundaryDelim =
            (tc == ' ' || tc == ':' || tc == ';' || tc == '(' || tc == ')' || tc == '#' || tc == '\t');
        if (isWordBoundaryDelim) {
            const QString wordBefore = before.mid(baseIndent.size());
            if (profile.indent.decreaseOnKeywords.contains(wordBefore)) {
                const auto matched = findMatchingOpenerIndent(prevLines, baseIndent, wordBefore, profile, style);
                const QString targetIndent = matched.has_value() ? *matched : dedentOneLevel(baseIndent, style);
                if (targetIndent != baseIndent) {
                    out.kind = DedentEdit::ReplaceLinePrefix;
                    out.replaceStartCol = 0;
                    out.replaceEndCol = cursorCol;
                    out.replacement = targetIndent + trimmedAfterIndent;
                    return out;
                }
            }
        }
    }

    return out;
}

DedentEdit computeNewlineKeywordDedent(const QString &currentLine,
                                       const QStringList &prevLines,
                                       const LanguageProfile &profile,
                                       const IndentStyle &style)
{
    DedentEdit out;
    if (profile.indent.decreaseOnKeywords.isEmpty())
        return out;

    const QString baseIndent = leadingWhitespace(currentLine);
    const QString rest = currentLine.mid(baseIndent.size());
    if (rest.isEmpty())
        return out;

    // Estrae il primo token identificatore a inizio riga (confine parola rigoroso: non '_' né alfanumerico dopo!)
    int endWord = 0;
    while (endWord < rest.size() && (rest.at(endWord).isLetterOrNumber() || rest.at(endWord) == '_'))
        ++endWord;
    if (endWord == 0)
        return out;
    const QString firstWord = rest.left(endWord);
    if (!profile.indent.decreaseOnKeywords.contains(firstWord))
        return out;

    // Verifica che il token sia a parola completa (fine riga o delimitatore non identificatore)
    if (endWord < rest.size()) {
        const QChar next = rest.at(endWord);
        if (next.isLetterOrNumber() || next == '_' || next == '-')
            return out;
    }

    const auto matched = findMatchingOpenerIndent(prevLines, baseIndent, firstWord, profile, style);
    const QString targetIndent = matched.has_value() ? *matched : dedentOneLevel(baseIndent, style);
    if (targetIndent == baseIndent)
        return out;

    out.kind = DedentEdit::ReplaceLinePrefix;
    out.replaceStartCol = 0;
    out.replaceEndCol = baseIndent.size();
    out.replacement = targetIndent;
    return out;
}

AutoCloseEdit computeAutoClose(const QString &currentLine,
                               int cursorCol,
                               const QString &typedChar,
                               bool hasSelection,
                               const QString &selectedText,
                               const LanguageProfile &profile)
{
    AutoCloseEdit out;
    if (!profile.indent.autoClose || typedChar.size() != 1)
        return out;

    const QChar ch = typedChar.at(0);
    if (ch == '`' && !profile.supportsBacktickStrings && profile.id != QLatin1String("markdown"))
        return out;
    // Apostrofo in LaTeX (testo italiano l'albero) e Rust (lifetime 'a) non va auto-chiuso
    const bool suppressSingleQuote =
        (ch == '\'' && (profile.isLatex || profile.id == QLatin1String("rust") || profile.id == QLatin1String("haskell")));
    if (suppressSingleQuote && !hasSelection)
        return out;

    // 1. Se c'è una selezione e si digita un delimitatore di apertura/virgoletta, avvolge la selezione!
    if (hasSelection) {
        const QChar close = matchingCloseFor(ch);
        if (!close.isNull()) {
            out.kind = AutoCloseEdit::WrapSelection;
            out.insertText = QString(ch) + selectedText + close;
            out.cursorOffset = 1 + selectedText.size();
            return out;
        }
        return out;
    }

    cursorCol = qBound(0, cursorCol, currentLine.size());
    const QChar prev = (cursorCol > 0) ? currentLine.at(cursorCol - 1) : QChar();
    const QChar next = (cursorCol < currentLine.size()) ? currentLine.at(cursorCol) : QChar();

    // 2. Scavalcamento della chiusura già presente subito a destra del cursore
    if (isClosingChar(ch) && next == ch) {
        // Non scavalcare una virgoletta preceduta da backslash di escape
        if (!(isQuoteChar(ch) && prev == '\\')) {
            out.kind = AutoCloseEdit::SkipOver;
            return out;
        }
    }

    // 3. Chiusura automatica
    const QChar close = matchingCloseFor(ch);
    if (close.isNull())
        return out;

    // Evita di inserire virgolette doppie dopo carattere escapato o adiacente a identificatori
    if (isQuoteChar(ch)) {
        if (prev == '\\' || prev.isLetterOrNumber() || prev == '_')
            return out;
        if (next.isLetterOrNumber() || next == '_')
            return out;
    } else {
        // Parentesi: chiudi automaticamente se il carattere successivo è fine riga, spazio o delimitatore di chiusura/punteggiatura
        if (!next.isNull() && !next.isSpace() &&
            !QStringLiteral(")]},;:.>").contains(next))
            return out;
    }

    out.kind = AutoCloseEdit::InsertPair;
    out.insertText = QString(ch) + close;
    out.cursorOffset = 1;
    return out;
}

bool shouldBackspacePair(const QString &currentLine, int cursorCol, const LanguageProfile &profile)
{
    if (!profile.indent.autoClose || cursorCol <= 0 || cursorCol >= currentLine.size())
        return false;
    const QChar prev = currentLine.at(cursorCol - 1);
    const QChar next = currentLine.at(cursorCol);
    const QChar expected = matchingCloseFor(prev);
    return !expected.isNull() && next == expected;
}

BlockEdit computeToggleComment(const QStringList &lines, const LanguageProfile &profile)
{
    BlockEdit out;
    if (lines.isEmpty())
        return out;

    // 1. Linguaggi con commento di riga (//, #, %, --, ;)
    if (!profile.lineComment.isEmpty()) {
        const QString tok = profile.lineComment;
        bool hasNonEmpty = false;
        bool allCommented = true;
        int minIndent = INT_MAX;

        for (const QString &line : lines) {
            if (line.trimmed().isEmpty())
                continue;
            hasNonEmpty = true;
            const QString lead = leadingWhitespace(line);
            minIndent = qMin(minIndent, int(lead.size()));
            if (!line.mid(lead.size()).startsWith(tok))
                allCommented = false;
        }
        if (!hasNonEmpty)
            return out;

        out.newLines.reserve(lines.size());
        for (const QString &line : lines) {
            if (line.trimmed().isEmpty()) {
                out.newLines.push_back(line);
                continue;
            }
            if (allCommented) {
                const QString lead = leadingWhitespace(line);
                QString rest = line.mid(lead.size() + tok.size());
                if (rest.startsWith(' '))
                    rest.remove(0, 1);
                out.newLines.push_back(lead + rest);
            } else {
                const int ins = qMin(minIndent, int(line.size()));
                out.newLines.push_back(line.left(ins) + tok + QLatin1Char(' ') + line.mid(ins));
            }
        }
        out.changed = true;
        return out;
    }

    // 2. Linguaggi con solo commento a blocco (HTML <!-- -->, XML <!-- -->, CSS /* */)
    if (!profile.blockCommentStart.isEmpty() && !profile.blockCommentEnd.isEmpty()) {
        const QString &bs = profile.blockCommentStart;
        const QString &be = profile.blockCommentEnd;
        const QString joined = lines.join('\n');
        const QString trimmed = joined.trimmed();
        if (trimmed.isEmpty())
            return out;

        const QString lead = leadingWhitespace(lines.first());
        if (trimmed.startsWith(bs) && trimmed.endsWith(be) && trimmed.size() >= bs.size() + be.size()) {
            QString inner = trimmed.mid(bs.size(), trimmed.size() - bs.size() - be.size());
            if (inner.startsWith(' '))
                inner.remove(0, 1);
            if (inner.endsWith(' '))
                inner.chop(1);
            out.newLines = (lead + inner).split('\n');
        } else {
            QStringList copy = lines;
            copy.first().insert(lead.size(), bs + QLatin1Char(' '));
            copy.last().append(QLatin1Char(' ') + be);
            out.newLines = copy;
        }
        out.changed = true;
        return out;
    }

    return out;
}

BlockEdit computeIndentBlock(const QStringList &lines, bool unindent, const IndentStyle &style)
{
    BlockEdit out;
    if (lines.isEmpty())
        return out;
    const QString unit = indentUnit(style);
    out.newLines.reserve(lines.size());
    for (const QString &line : lines) {
        if (!unindent) {
            if (line.isEmpty()) {
                out.newLines.push_back(line);
            } else {
                out.newLines.push_back(unit + line);
                out.changed = true;
            }
        } else {
            const QString lead = leadingWhitespace(line);
            const QString ded = dedentOneLevel(lead, style);
            if (ded != lead) {
                out.newLines.push_back(ded + line.mid(lead.size()));
                out.changed = true;
            } else {
                out.newLines.push_back(line);
            }
        }
    }
    return out;
}

} // namespace AutoIndent
