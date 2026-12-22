#include "CompletionIndex.h"

#include <QHash>
#include <algorithm>

namespace {

struct Raw {
    const char *trigger;
    const char *snippet; // nullptr = uguale al trigger
    const char *detail;
    const char *package;
    bool math;
    int priority;
};

// Comandi con argomenti e modelli.
const Raw kCommands[] = {
    {"\\frac", "\\frac{$1}{$2}$0", "frazione", "", true, 100},
    {"\\dfrac", "\\dfrac{$1}{$2}$0", "frazione in stile display", "amsmath", true, 40},
    {"\\tfrac", "\\tfrac{$1}{$2}$0", "frazione in stile testo", "amsmath", true, 30},
    {"\\sqrt", "\\sqrt{$1}$0", "radice quadrata", "", true, 80},
    {"\\sum", "\\sum_{$1}^{$2}$0", "sommatoria con limiti", "", true, 90},
    {"\\prod", "\\prod_{$1}^{$2}$0", "produttoria con limiti", "", true, 60},
    {"\\int", "\\int_{$1}^{$2}$0", "integrale con estremi", "", true, 80},
    {"\\oint", "\\oint_{$1}$0", "integrale di linea chiuso", "", true, 20},
    {"\\lim", "\\lim_{$1}$0", "limite", "", true, 70},
    {"\\bigcup", "\\bigcup_{$1}^{$2}$0", "unione indicizzata", "", true, 40},
    {"\\bigcap", "\\bigcap_{$1}^{$2}$0", "intersezione indicizzata", "", true, 40},
    {"\\binom", "\\binom{$1}{$2}$0", "coefficiente binomiale", "amsmath", true, 50},
    {"\\hat", "\\hat{$1}$0", "accento circonflesso", "", true, 60},
    {"\\bar", "\\bar{$1}$0", "barra", "", true, 50},
    {"\\vec", "\\vec{$1}$0", "vettore", "", true, 50},
    {"\\tilde", "\\tilde{$1}$0", "tilde", "", true, 40},
    {"\\dot", "\\dot{$1}$0", "punto (derivata)", "", true, 30},
    {"\\overline", "\\overline{$1}$0", "sopralineato", "", true, 50},
    {"\\underline", "\\underline{$1}$0", "sottolineato", "", false, 40},
    {"\\overbrace", "\\overbrace{$1}^{$2}$0", "graffa superiore", "", true, 20},
    {"\\underbrace", "\\underbrace{$1}_{$2}$0", "graffa inferiore", "", true, 20},
    {"\\mathbb", "\\mathbb{$1}$0", "lettere da lavagna (N, Z, R)", "amssymb", true, 70},
    {"\\mathcal", "\\mathcal{$1}$0", "lettere calligrafiche", "", true, 60},
    {"\\mathrm", "\\mathrm{$1}$0", "tondo in matematica", "", true, 50},
    {"\\mathbf", "\\mathbf{$1}$0", "grassetto in matematica", "", true, 50},
    {"\\mathit", "\\mathit{$1}$0", "corsivo in matematica", "", true, 20},
    {"\\mathsf", "\\mathsf{$1}$0", "senza grazie in matematica", "", true, 20},
    {"\\mathtt", "\\mathtt{$1}$0", "monospazio in matematica", "", true, 20},
    {"\\operatorname", "\\operatorname{$1}$0", "nome di operatore", "amsmath", true, 40},
    {"\\text", "\\text{$1}$0", "testo dentro una formula", "amsmath", true, 70},
    {"\\left(", "\\left( $1 \\right)$0", "parentesi tonde adattive", "", true, 50},
    {"\\left[", "\\left[ $1 \\right]$0", "parentesi quadre adattive", "", true, 40},
    {"\\left\\{", "\\left\\{ $1 \\right\\}$0", "graffe adattive", "", true, 40},
    {"\\left|", "\\left| $1 \\right|$0", "valore assoluto adattivo", "", true, 40},
    {"\\pmod", "\\pmod{$1}$0", "modulo tra parentesi", "", true, 30},
    {"\\begin", "\\begin{$1}\n\t$0\n\\end{$1}", "ambiente: apertura e chiusura", "", false, 100},
    {"\\end", "\\end{$1}$0", "chiusura di ambiente", "", false, 50},
    {"\\section", "\\section{$1}$0", "sezione", "", false, 80},
    {"\\section*", "\\section*{$1}$0", "sezione senza numero", "", false, 40},
    {"\\subsection", "\\subsection{$1}$0", "sottosezione", "", false, 70},
    {"\\subsubsection", "\\subsubsection{$1}$0", "sotto-sottosezione", "", false, 40},
    {"\\paragraph", "\\paragraph{$1}$0", "paragrafo", "", false, 30},
    {"\\chapter", "\\chapter{$1}$0", "capitolo (book, report)", "", false, 50},
    {"\\part", "\\part{$1}$0", "parte", "", false, 10},
    {"\\textbf", "\\textbf{$1}$0", "grassetto", "", false, 80},
    {"\\textit", "\\textit{$1}$0", "corsivo", "", false, 70},
    {"\\texttt", "\\texttt{$1}$0", "monospazio", "", false, 60},
    {"\\textsc", "\\textsc{$1}$0", "maiuscoletto", "", false, 30},
    {"\\textrm", "\\textrm{$1}$0", "tondo", "", false, 20},
    {"\\emph", "\\emph{$1}$0", "enfasi", "", false, 80},
    {"\\footnote", "\\footnote{$1}$0", "nota a piè di pagina", "", false, 60},
    {"\\label", "\\label{$1}$0", "etichetta", "", false, 80},
    {"\\ref", "\\ref{$1}$0", "riferimento a un'etichetta", "", false, 80},
    {"\\eqref", "\\eqref{$1}$0", "riferimento a un'equazione", "amsmath", false, 60},
    {"\\pageref", "\\pageref{$1}$0", "pagina di un'etichetta", "", false, 30},
    {"\\autoref", "\\autoref{$1}$0", "riferimento con nome", "hyperref", false, 30},
    {"\\cref", "\\cref{$1}$0", "riferimento intelligente", "cleveref", false, 30},
    {"\\cite", "\\cite{$1}$0", "citazione bibliografica", "", false, 90},
    {"\\citep", "\\citep{$1}$0", "citazione tra parentesi", "natbib", false, 30},
    {"\\citet", "\\citet{$1}$0", "citazione testuale", "natbib", false, 30},
    {"\\parencite", "\\parencite{$1}$0", "citazione tra parentesi", "biblatex", false, 30},
    {"\\textcite", "\\textcite{$1}$0", "citazione testuale", "biblatex", false, 30},
    {"\\includegraphics", "\\includegraphics[width=$1\\linewidth]{$2}$0", "immagine", "graphicx", false, 70},
    {"\\caption", "\\caption{$1}$0", "didascalia", "", false, 60},
    {"\\usepackage", "\\usepackage{$1}$0", "carica un pacchetto", "", false, 70},
    {"\\documentclass", "\\documentclass{$1}$0", "classe del documento", "", false, 60},
    {"\\title", "\\title{$1}$0", "titolo", "", false, 50},
    {"\\author", "\\author{$1}$0", "autore", "", false, 50},
    {"\\date", "\\date{$1}$0", "data", "", false, 40},
    {"\\input", "\\input{$1}$0", "includi un file", "", false, 50},
    {"\\include", "\\include{$1}$0", "includi un capitolo", "", false, 40},
    {"\\bibliography", "\\bibliography{$1}$0", "file .bib (BibTeX)", "", false, 40},
    {"\\bibliographystyle", "\\bibliographystyle{$1}$0", "stile bibliografico", "", false, 30},
    {"\\addbibresource", "\\addbibresource{$1}$0", "file .bib (biblatex)", "biblatex", false, 30},
    {"\\newcommand", "\\newcommand{$1}{$2}$0", "nuovo comando", "", false, 40},
    {"\\renewcommand", "\\renewcommand{$1}{$2}$0", "ridefinisci un comando", "", false, 30},
    {"\\newtheorem", "\\newtheorem{$1}{$2}$0", "nuovo ambiente teorema", "amsthm", false, 30},
    {"\\vspace", "\\vspace{$1}$0", "spazio verticale", "", false, 40},
    {"\\hspace", "\\hspace{$1}$0", "spazio orizzontale", "", false, 40},
    {"\\href", "\\href{$1}{$2}$0", "collegamento", "hyperref", false, 40},
    {"\\url", "\\url{$1}$0", "indirizzo web", "url", false, 40},
    {"\\item", "\\item $0", "voce di elenco", "", false, 90},
};

// Comandi senza argomenti e simboli.
const Raw kSymbols[] = {
    {"\\maketitle", nullptr, "crea il titolo", "", false, 50},
    {"\\tableofcontents", nullptr, "indice", "", false, 40},
    {"\\newpage", nullptr, "nuova pagina", "", false, 50},
    {"\\clearpage", nullptr, "nuova pagina dopo le figure", "", false, 30},
    {"\\noindent", nullptr, "senza rientro", "", false, 40},
    {"\\centering", nullptr, "centra", "", false, 50},
    {"\\hline", nullptr, "linea orizzontale di tabella", "", false, 40},
    {"\\today", nullptr, "data odierna", "", false, 30},
    {"\\LaTeX", nullptr, "logo LaTeX", "", false, 20},
    {"\\bigskip", nullptr, "spazio grande", "", false, 20},
    {"\\medskip", nullptr, "spazio medio", "", false, 20},
    {"\\smallskip", nullptr, "spazio piccolo", "", false, 20},
    {"\\linewidth", nullptr, "larghezza della riga", "", false, 20},
    {"\\textwidth", nullptr, "larghezza del testo", "", false, 20},
    {"\\printbibliography", nullptr, "stampa la bibliografia", "biblatex", false, 30},
    {"\\qquad", nullptr, "spazio doppio", "", false, 30},
    {"\\quad", nullptr, "spazio", "", false, 40},
    {"\\ldots", nullptr, "puntini bassi", "", false, 50},
    {"\\cdots", nullptr, "puntini centrati", "", true, 50},
    {"\\vdots", nullptr, "puntini verticali", "", true, 20},
    {"\\ddots", nullptr, "puntini diagonali", "", true, 20},
    {"\\dots", nullptr, "puntini", "amsmath", false, 40},
    {"\\cdot", nullptr, "punto centrato", "", true, 60},
    {"\\times", nullptr, "per", "", true, 50},
    {"\\div", nullptr, "diviso", "", true, 20},
    {"\\pm", nullptr, "più o meno", "", true, 30},
    {"\\mp", nullptr, "meno o più", "", true, 10},
    {"\\leq", nullptr, "minore o uguale", "", true, 60},
    {"\\geq", nullptr, "maggiore o uguale", "", true, 60},
    {"\\neq", nullptr, "diverso", "", true, 60},
    {"\\approx", nullptr, "circa uguale", "", true, 40},
    {"\\equiv", nullptr, "equivalente", "", true, 40},
    {"\\sim", nullptr, "simile", "", true, 30},
    {"\\simeq", nullptr, "simile o uguale", "", true, 20},
    {"\\cong", nullptr, "congruente", "", true, 20},
    {"\\propto", nullptr, "proporzionale", "", true, 20},
    {"\\in", nullptr, "appartiene", "", true, 60},
    {"\\notin", nullptr, "non appartiene", "", true, 40},
    {"\\ni", nullptr, "contiene come elemento", "", true, 10},
    {"\\subset", nullptr, "sottoinsieme proprio", "", true, 40},
    {"\\subseteq", nullptr, "sottoinsieme", "", true, 50},
    {"\\supset", nullptr, "sovrainsieme proprio", "", true, 20},
    {"\\supseteq", nullptr, "sovrainsieme", "", true, 20},
    {"\\cup", nullptr, "unione", "", true, 50},
    {"\\cap", nullptr, "intersezione", "", true, 50},
    {"\\setminus", nullptr, "differenza insiemistica", "", true, 40},
    {"\\emptyset", nullptr, "insieme vuoto", "", true, 50},
    {"\\varnothing", nullptr, "insieme vuoto", "amssymb", true, 30},
    {"\\forall", nullptr, "per ogni", "", true, 50},
    {"\\exists", nullptr, "esiste", "", true, 50},
    {"\\nexists", nullptr, "non esiste", "amssymb", true, 20},
    {"\\neg", nullptr, "negazione", "", true, 40},
    {"\\land", nullptr, "e logico", "", true, 40},
    {"\\lor", nullptr, "o logico", "", true, 40},
    {"\\wedge", nullptr, "e logico", "", true, 30},
    {"\\vee", nullptr, "o logico", "", true, 30},
    {"\\to", nullptr, "freccia", "", true, 60},
    {"\\rightarrow", nullptr, "freccia a destra", "", true, 40},
    {"\\leftarrow", nullptr, "freccia a sinistra", "", true, 30},
    {"\\leftrightarrow", nullptr, "freccia doppia", "", true, 20},
    {"\\Rightarrow", nullptr, "implica", "", true, 50},
    {"\\Leftarrow", nullptr, "è implicato da", "", true, 20},
    {"\\Leftrightarrow", nullptr, "se e solo se", "", true, 40},
    {"\\iff", nullptr, "se e solo se", "", true, 40},
    {"\\implies", nullptr, "implica", "amsmath", true, 40},
    {"\\mapsto", nullptr, "si associa a", "", true, 30},
    {"\\longrightarrow", nullptr, "freccia lunga", "", true, 20},
    {"\\hookrightarrow", nullptr, "iniezione", "", true, 10},
    {"\\infty", nullptr, "infinito", "", true, 60},
    {"\\partial", nullptr, "derivata parziale", "", true, 40},
    {"\\nabla", nullptr, "nabla", "", true, 20},
    {"\\circ", nullptr, "composizione", "", true, 30},
    {"\\mid", nullptr, "barra verticale (tale che)", "", true, 30},
    {"\\colon", nullptr, "due punti", "", true, 20},
    {"\\langle", nullptr, "parentesi angolare sinistra", "", true, 30},
    {"\\rangle", nullptr, "parentesi angolare destra", "", true, 30},
    {"\\lfloor", nullptr, "parte intera inferiore, apertura", "", true, 20},
    {"\\rfloor", nullptr, "parte intera inferiore, chiusura", "", true, 20},
    {"\\lceil", nullptr, "parte intera superiore, apertura", "", true, 20},
    {"\\rceil", nullptr, "parte intera superiore, chiusura", "", true, 20},
    {"\\vdash", nullptr, "deduce", "", true, 10},
    {"\\models", nullptr, "modella", "", true, 10},
    {"\\top", nullptr, "vero", "", true, 10},
    {"\\bot", nullptr, "falso", "", true, 10},
    {"\\perp", nullptr, "perpendicolare", "", true, 10},
    {"\\ell", nullptr, "elle corsiva", "", true, 10},
    {"\\hbar", nullptr, "acca tagliata", "", true, 10},
    {"\\aleph", nullptr, "aleph", "", true, 10},
    {"\\log", nullptr, "logaritmo", "", true, 40},
    {"\\ln", nullptr, "logaritmo naturale", "", true, 40},
    {"\\exp", nullptr, "esponenziale", "", true, 20},
    {"\\sin", nullptr, "seno", "", true, 30},
    {"\\cos", nullptr, "coseno", "", true, 30},
    {"\\tan", nullptr, "tangente", "", true, 20},
    {"\\max", nullptr, "massimo", "", true, 30},
    {"\\min", nullptr, "minimo", "", true, 30},
    {"\\sup", nullptr, "estremo superiore", "", true, 20},
    {"\\inf", nullptr, "estremo inferiore", "", true, 20},
    {"\\det", nullptr, "determinante", "", true, 10},
    {"\\gcd", nullptr, "massimo comun divisore", "", true, 10},
    {"\\bmod", nullptr, "modulo", "", true, 10},
};

const char *kGreek[] = {"alpha", "beta", "gamma", "delta", "epsilon", "varepsilon", "zeta", "eta",
                        "theta", "vartheta", "iota", "kappa", "lambda", "mu", "nu", "xi", "pi",
                        "rho", "sigma", "tau", "upsilon", "phi", "varphi", "chi", "psi", "omega",
                        "Gamma", "Delta", "Theta", "Lambda", "Xi", "Pi", "Sigma", "Phi", "Psi", "Omega"};

const Raw kEnvironments[] = {
    {"document", nullptr, "corpo del documento", "", false, 50},
    {"itemize", nullptr, "elenco puntato", "", false, 90},
    {"enumerate", nullptr, "elenco numerato", "", false, 80},
    {"description", nullptr, "elenco descrittivo", "", false, 30},
    {"equation", nullptr, "equazione numerata", "", false, 80},
    {"equation*", nullptr, "equazione senza numero", "amsmath", false, 50},
    {"align", nullptr, "equazioni allineate", "amsmath", false, 70},
    {"align*", nullptr, "equazioni allineate senza numero", "amsmath", false, 60},
    {"gather", nullptr, "equazioni centrate", "amsmath", false, 20},
    {"multline", nullptr, "equazione su più righe", "amsmath", false, 10},
    {"cases", nullptr, "definizione per casi", "amsmath", false, 40},
    {"matrix", nullptr, "matrice", "amsmath", false, 20},
    {"pmatrix", nullptr, "matrice tra parentesi tonde", "amsmath", false, 40},
    {"bmatrix", nullptr, "matrice tra parentesi quadre", "amsmath", false, 30},
    {"array", nullptr, "tabella matematica", "", false, 20},
    {"tabular", nullptr, "tabella", "", false, 60},
    {"table", nullptr, "tabella mobile", "", false, 50},
    {"figure", nullptr, "figura mobile", "", false, 60},
    {"center", nullptr, "centrato", "", false, 40},
    {"flushleft", nullptr, "allineato a sinistra", "", false, 10},
    {"flushright", nullptr, "allineato a destra", "", false, 10},
    {"quote", nullptr, "citazione breve", "", false, 20},
    {"verbatim", nullptr, "testo letterale", "", false, 30},
    {"abstract", nullptr, "sommario", "", false, 30},
    {"theorem", nullptr, "teorema (dopo \\newtheorem)", "amsthm", false, 50},
    {"lemma", nullptr, "lemma (dopo \\newtheorem)", "amsthm", false, 40},
    {"definition", nullptr, "definizione (dopo \\newtheorem)", "amsthm", false, 40},
    {"corollary", nullptr, "corollario (dopo \\newtheorem)", "amsthm", false, 20},
    {"proposition", nullptr, "proposizione (dopo \\newtheorem)", "amsthm", false, 20},
    {"example", nullptr, "esempio (dopo \\newtheorem)", "amsthm", false, 20},
    {"remark", nullptr, "osservazione (dopo \\newtheorem)", "amsthm", false, 20},
    {"proof", nullptr, "dimostrazione", "amsthm", false, 60},
    {"minipage", nullptr, "minipagina", "", false, 20},
    {"tikzpicture", nullptr, "disegno TikZ", "tikz", false, 30},
    {"lstlisting", nullptr, "codice sorgente", "listings", false, 20},
    {"frame", nullptr, "diapositiva", "beamer", false, 20},
};

std::vector<CompletionEntry> build(const Raw *begin, const Raw *end)
{
    std::vector<CompletionEntry> out;
    for (const Raw *r = begin; r != end; ++r) {
        CompletionEntry e;
        e.trigger = QString::fromUtf8(r->trigger);
        e.snippet = r->snippet ? QString::fromUtf8(r->snippet) : e.trigger;
        e.detail = QString::fromUtf8(r->detail);
        e.package = QString::fromUtf8(r->package);
        e.mathOnly = r->math;
        e.priority = r->priority;
        out.push_back(e);
    }
    return out;
}

bool byTrigger(const CompletionEntry &a, const CompletionEntry &b) { return a.trigger < b.trigger; }

template <class Pred>
std::vector<const CompletionEntry *> lookup(const std::vector<CompletionEntry> &v, const QString &prefix, int limit, Pred rank)
{
    std::vector<const CompletionEntry *> exact;
    auto it = std::lower_bound(v.begin(), v.end(), prefix,
                               [](const CompletionEntry &e, const QString &p) { return e.trigger < p; });
    for (; it != v.end() && it->trigger.startsWith(prefix); ++it)
        exact.push_back(&*it);
    // Corrispondenze senza distinzione tra maiuscole e minuscole, dopo le altre.
    std::vector<const CompletionEntry *> loose;
    for (const auto &e : v)
        if (!e.trigger.startsWith(prefix) && e.trigger.startsWith(prefix, Qt::CaseInsensitive))
            loose.push_back(&e);
    std::stable_sort(exact.begin(), exact.end(), rank);
    std::stable_sort(loose.begin(), loose.end(), rank);
    exact.insert(exact.end(), loose.begin(), loose.end());
    if (int(exact.size()) > limit)
        exact.resize(limit);
    return exact;
}

} // namespace

CompletionIndex::CompletionIndex()
{
    m_commands = build(std::begin(kCommands), std::end(kCommands));
    auto symbols = build(std::begin(kSymbols), std::end(kSymbols));
    m_commands.insert(m_commands.end(), symbols.begin(), symbols.end());
    for (const char *g : kGreek) {
        CompletionEntry e;
        e.trigger = "\\" + QString::fromLatin1(g);
        e.snippet = e.trigger;
        e.detail = "lettera greca";
        e.mathOnly = true;
        e.priority = 35;
        m_commands.push_back(e);
    }
    std::stable_sort(m_commands.begin(), m_commands.end(), byTrigger);
    // Rimuove eventuali doppioni mantenendo il primo.
    m_commands.erase(std::unique(m_commands.begin(), m_commands.end(),
                                 [](const CompletionEntry &a, const CompletionEntry &b) { return a.trigger == b.trigger; }),
                     m_commands.end());
    m_envs = build(std::begin(kEnvironments), std::end(kEnvironments));
    std::stable_sort(m_envs.begin(), m_envs.end(), byTrigger);
}

const CompletionIndex &CompletionIndex::instance()
{
    static const CompletionIndex index;
    return index;
}

std::vector<const CompletionEntry *> CompletionIndex::commands(const QString &prefix, bool mathMode, int limit) const
{
    return lookup(m_commands, prefix, limit, [mathMode, &prefix](const CompletionEntry *a, const CompletionEntry *b) {
        // Corrispondenza esatta prima, poi pertinenza al contesto, poi priorità, poi lunghezza.
        bool ea = a->trigger == prefix, eb = b->trigger == prefix;
        if (ea != eb)
            return ea;
        bool fa = mathMode || !a->mathOnly, fb = mathMode || !b->mathOnly;
        if (fa != fb)
            return fa;
        if (a->priority != b->priority)
            return a->priority > b->priority;
        return a->trigger.size() < b->trigger.size();
    });
}

std::vector<const CompletionEntry *> CompletionIndex::environments(const QString &prefix, int limit) const
{
    return lookup(m_envs, prefix, limit, [](const CompletionEntry *a, const CompletionEntry *b) {
        if (a->priority != b->priority)
            return a->priority > b->priority;
        return a->trigger.size() < b->trigger.size();
    });
}

QString CompletionIndex::environmentBody(const QString &env) const
{
    static const QHash<QString, QString> bodies{
        {"itemize", "\\item $0"},
        {"enumerate", "\\item $0"},
        {"description", "\\item[$2] $0"},
        {"figure", "\\centering\n\t\\includegraphics[width=0.8\\linewidth]{$2}\n\t\\caption{$3}\n\t\\label{fig:$4}$0"},
        {"table", "\\centering\n\t\\begin{tabular}{$2}\n\t$0\n\t\\end{tabular}\n\t\\caption{$3}"},
        {"tabular", "$0"},
        {"cases", "$2 & \\text{se } $3 \\\\\n\t$0 & \\text{altrimenti}"},
    };
    return bodies.value(env, "$0");
}

ExpandedSnippet expandSnippet(const QString &snippet, const QString &indent)
{
    ExpandedSnippet out;
    QHash<int, QString> defaults;
    const QString unit = QStringLiteral("  ");
    for (int i = 0; i < snippet.size(); ++i) {
        QChar c = snippet.at(i);
        if (c == '$' && i + 1 < snippet.size()) {
            QChar d = snippet.at(i + 1);
            if (d == '$') {
                out.text += '$';
                ++i;
                continue;
            }
            if (d.isDigit()) {
                // Un campo ripetuto riprende il testo già compilato della prima occorrenza.
                const QString def = defaults.value(d.digitValue());
                out.fields.push_back({d.digitValue(), int(out.text.size()), int(def.size())});
                out.text += def;
                ++i;
                continue;
            }
            if (d == '{' && i + 3 < snippet.size() && snippet.at(i + 2).isDigit() &&
                (snippet.at(i + 3) == ':' || snippet.at(i + 3) == '}')) {
                const int number = snippet.at(i + 2).digitValue();
                int depth = 1, j = i + 3;
                const int from = snippet.at(j) == ':' ? j + 1 : j;
                for (j = from; j < snippet.size(); ++j) {
                    if (snippet.at(j) == '\\')
                        ++j;
                    else if (snippet.at(j) == '{')
                        ++depth;
                    else if (snippet.at(j) == '}' && --depth == 0)
                        break;
                }
                const QString def = from < j ? snippet.mid(from, j - from) : defaults.value(number);
                defaults.insert(number, def);
                out.fields.push_back({number, int(out.text.size()), int(def.size())});
                out.text += def;
                i = j;
                continue;
            }
        }
        if (c == '\n') {
            out.text += '\n';
            out.text += indent;
            continue;
        }
        if (c == '\t') {
            out.text += unit;
            continue;
        }
        out.text += c;
    }
    return out;
}
