#include "FormulaLibrary.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {

// Minuscolo e senza accenti: "Complessità" → "complessita".
QString folded(const QString &s)
{
    QString out;
    for (QChar c : s.normalized(QString::NormalizationForm_D))
        if (c.category() != QChar::Mark_NonSpacing)
            out += c.toLower();
    return out;
}

QString readUtf8(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

// Contenuto della graffa che si apre in "open"; end = posizione dopo la chiusura, -1 se non bilanciata.
QString bracedArg(const QString &s, int open, int &end)
{
    int depth = 0;
    for (int i = open; i < s.size(); ++i) {
        if (s.at(i) == '\\') {
            ++i;
        } else if (s.at(i) == '{') {
            ++depth;
        } else if (s.at(i) == '}' && --depth == 0) {
            end = i + 1;
            return s.mid(open + 1, i - open - 1);
        }
    }
    end = -1;
    return {};
}

} // namespace

FormulaLibrary &FormulaLibrary::instance()
{
    static FormulaLibrary lib;
    return lib;
}

FormulaLibrary::FormulaLibrary() { reload(); }

QString FormulaLibrary::userFilePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/Lesto/formule.txt");
}

QString FormulaLibrary::ensureUserFile()
{
    const QString path = userFilePath();
    if (QFileInfo::exists(path))
        return path;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        f.write("# Le tue formule, una per riga:  nome ;; formula ;; descrizione ;; parole chiave\n"
                "# Il nome usa solo lettere: nel testo si richiama con \\nome. Diventano attive appena salvi.\n"
                "# ${1:testo} è un campo (Tab passa al successivo); \\[ ... \\] rende la formula centrata.\n"
                "# Esempio (togli il cancelletto):\n"
                "# media ;; \\bar{${1:x}} = \\frac{1}{${2:n}} \\sum_{i=1}^{${2:n}} ${1:x}_i ;; media aritmetica ;; statistica\n");
    return path;
}

std::vector<CompletionEntry> FormulaLibrary::parse(const QString &text)
{
    static const QRegularExpression nameRe(QStringLiteral("^[A-Za-z]{2,}$"));
    std::vector<CompletionEntry> out;
    QString section;
    for (const QString &raw : text.split('\n')) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        if (line.startsWith(QLatin1String("== "))) {
            section = line.mid(3).trimmed();
            continue;
        }
        const QStringList cols = line.split(QStringLiteral(";;"));
        if (cols.size() < 2)
            continue;
        const QString name = cols.at(0).trimmed();
        QString body = cols.at(1).trimmed();
        if (body.isEmpty() || !nameRe.match(name).hasMatch())
            continue;
        CompletionEntry e;
        if (body.startsWith(QLatin1String("\\[")) && body.endsWith(QLatin1String("\\]"))) {
            e.display = true;
            body = body.mid(2, body.size() - 4).trimmed();
        }
        e.trigger = '\\' + name;
        e.snippet = body;
        e.detail = cols.value(2).trimmed();
        e.keywords = folded(cols.value(3)).split(' ', Qt::SkipEmptyParts);
        e.section = section;
        e.mathOnly = true;
        e.formula = true;
        out.push_back(e);
    }
    return out;
}

void FormulaLibrary::reload()
{
    // Le formule personali vengono prima e sostituiscono quelle integrate con lo stesso nome.
    std::vector<CompletionEntry> merged = parse(readUtf8(userFilePath()));
    for (CompletionEntry &e : merged)
        if (e.section.isEmpty())
            e.section = QStringLiteral("Le mie formule");
    QStringList names;
    for (const CompletionEntry &e : merged)
        names << e.trigger;
    for (const CompletionEntry &e : parse(readUtf8(QStringLiteral(":/formule/informatica-teorica.txt"))))
        if (!names.contains(e.trigger))
            merged.push_back(e);
    if (m_entries)
        m_retired.push_back(m_entries);
    m_entries = std::make_shared<const std::vector<CompletionEntry>>(std::move(merged));
}

std::vector<const CompletionEntry *> FormulaLibrary::byPrefix(const QString &prefix, int limit) const
{
    const QString word = folded(prefix.mid(1));
    std::vector<const CompletionEntry *> exact, names, keywords;
    if (word.size() < 2)
        return exact;
    for (const CompletionEntry &e : *m_entries) {
        const QString name = e.trigger.mid(1).toLower();
        if (name == word) {
            exact.push_back(&e);
        } else if (name.startsWith(word)) {
            names.push_back(&e);
        } else if (word.size() >= 3) {
            for (const QString &k : e.keywords) {
                if (k.startsWith(word)) {
                    keywords.push_back(&e);
                    break;
                }
            }
        }
    }
    exact.insert(exact.end(), names.begin(), names.end());
    exact.insert(exact.end(), keywords.begin(), keywords.end());
    if (int(exact.size()) > limit)
        exact.resize(limit);
    return exact;
}

std::vector<const CompletionEntry *> FormulaLibrary::search(const QString &query) const
{
    QString q = folded(query);
    q.remove('\\');
    const QStringList words = q.split(' ', Qt::SkipEmptyParts);
    std::vector<const CompletionEntry *> first, rest, bySection;
    for (const CompletionEntry &e : *m_entries) {
        const QString name = e.trigger.mid(1).toLower();
        const QString hay = name + ' ' + folded(e.detail) + ' ' + e.keywords.join(' ');
        const QString section = folded(e.section);
        bool own = true, all = true; // own: trovata senza ricorrere al titolo della sezione
        for (const QString &w : words) {
            const bool here = hay.contains(w);
            own = own && here;
            all = all && (here || section.contains(w));
        }
        if (all)
            (!own ? bySection : !words.isEmpty() && name.startsWith(words.first()) ? first : rest).push_back(&e);
    }
    first.insert(first.end(), rest.begin(), rest.end());
    first.insert(first.end(), bySection.begin(), bySection.end());
    return first;
}

QString prettyMath(const QString &snippet)
{
    static const QHash<QString, QString> glyphs{
        {"alpha", "α"}, {"beta", "β"}, {"gamma", "γ"}, {"delta", "δ"}, {"varepsilon", "ε"}, {"varphi", "φ"},
        {"rho", "ρ"}, {"mu", "μ"}, {"Sigma", "Σ"}, {"Gamma", "Γ"}, {"Pi", "Π"}, {"Delta", "Δ"}, {"Omega", "Ω"},
        {"forall", "∀"}, {"exists", "∃"}, {"in", "∈"}, {"notin", "∉"}, {"subset", "⊂"}, {"subseteq", "⊆"},
        {"cup", "∪"}, {"cap", "∩"}, {"bigcup", "⋃"}, {"setminus", "∖"}, {"emptyset", "∅"}, {"times", "×"},
        {"to", "→"}, {"Rightarrow", "⇒"}, {"implies", "⇒"}, {"iff", "⇔"}, {"leftrightarrow", "↔"}, {"vdash", "⊢"},
        {"land", "∧"}, {"lor", "∨"}, {"neg", "¬"}, {"leq", "≤"}, {"geq", "≥"}, {"neq", "≠"}, {"mid", "|"},
        {"dots", "…"}, {"cdot", "·"}, {"downarrow", "↓"}, {"uparrow", "↑"}, {"diamond", "◇"}, {"aleph", "ℵ"},
        {"langle", "⟨"}, {"rangle", "⟩"}, {"sum", "∑"}, {"log", "log"}, {"min", "min"}, {"Pr", "Pr"},
        {"quad", " "}, {"qquad", "  "}, {"left", ""}, {"right", ""}, {"hat", "^"}, {"overline", "¬"},
        {"widetilde", "~"}, {"not", ""}};
    static const QHash<QString, QString> board{{"N", "ℕ"}, {"R", "ℝ"}, {"Z", "ℤ"}};
    QString s = snippet;
    static const QRegularExpression field(QStringLiteral("\\$\\{?\\d(:)?"));
    static const QRegularExpression env(QStringLiteral("\\\\(begin|end)\\{[a-z*]+\\}"));
    static const QRegularExpression bb(QStringLiteral("\\\\mathbb\\{([NRZ])\\}"));
    for (auto m = bb.match(s); m.hasMatch(); m = bb.match(s))
        s.replace(m.capturedStart(), m.capturedLength(), board.value(m.captured(1)));
    s.remove(field);
    s.remove(env);
    QString out;
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == '\\' && i + 1 < s.size()) {
            int j = i + 1;
            while (j < s.size() && s.at(j).isLetter())
                ++j;
            if (j == i + 1) {
                const QChar d = s.at(j);
                out += d == '\\' ? QStringLiteral("; ") : (d == '{' || d == '}' || d == '#') ? QString(d) : QStringLiteral(" ");
                i = j;
            } else {
                out += glyphs.value(s.mid(i + 1, j - i - 1));
                i = j - 1;
            }
        } else if (c != '{' && c != '}' && c != '&' && c != '$') {
            out += c == '\n' ? QChar(' ') : c;
        }
    }
    return out.simplified();
}

QString wrapInMath(const CompletionEntry &entry, bool atLineStart)
{
    QString body = entry.snippet;
    if (body.endsWith(QLatin1String("$0")))
        body.chop(2);
    if (entry.display)
        return (atLineStart ? QString() : QStringLiteral("\n")) + QStringLiteral("\\[\n\t") + body +
               QStringLiteral("\n\\]\n$0");
    return QStringLiteral("$$") + body + QStringLiteral("$$$0"); // "$$" = un dollaro letterale
}

DocumentMacros parseDocumentMacros(const QString &preamble)
{
    static const QRegularExpression re(QStringLiteral(
        "\\\\(?:(newcommand|renewcommand|providecommand|DeclareMathOperator)\\*?\\s*\\{?\\s*(\\\\[A-Za-z]+)\\s*\\}?"
        "\\s*(?:\\[(\\d)\\])?(\\s*\\[[^\\]]*\\])?|newtheorem\\*?\\s*\\{([A-Za-z]+\\*?)\\})"));
    static const QRegularExpression mathBody(QStringLiteral("\\\\math[a-z]+|[_^]|\\\\(leq?|geq?|to|in|sum|hat|var[a-z]+)\\b"));
    DocumentMacros out;
    for (auto it = re.globalMatch(preamble); it.hasNext();) {
        const auto m = it.next();
        const int lineStart = preamble.lastIndexOf('\n', m.capturedStart()) + 1;
        if (preamble.mid(lineStart, m.capturedStart() - lineStart).contains('%'))
            continue;
        int end = 0;
        const int open = preamble.indexOf('{', m.capturedEnd());
        const QString body = open < 0 ? QString() : bracedArg(preamble, open, end);
        CompletionEntry e;
        e.priority = 95;
        if (!m.captured(5).isEmpty()) {
            e.trigger = m.captured(5);
            e.snippet = e.trigger;
            e.detail = body.isEmpty() ? QStringLiteral("ambiente del documento") : body + QStringLiteral(" (del documento)");
            out.environments.push_back(e);
            continue;
        }
        e.trigger = m.captured(2);
        e.snippet = e.trigger;
        const int args = m.captured(3).toInt() - (m.captured(4).isEmpty() ? 0 : 1);
        for (int i = 1; i <= args; ++i)
            e.snippet += QStringLiteral("{$%1}").arg(i);
        if (args > 0)
            e.snippet += QStringLiteral("$0");
        e.mathOnly = m.captured(1) == QLatin1String("DeclareMathOperator") ||
                     (mathBody.match(body).hasMatch() && !body.contains('$') &&
                      !body.contains(QLatin1String("\\ensuremath")) && !body.contains(QLatin1String("\\text")));
        e.detail = QStringLiteral("definito nel documento");
        out.commands.push_back(e);
    }
    return out;
}
