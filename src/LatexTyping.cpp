// Scrittura assistita in LaTeX: elenchi, dollari, stili, ambienti collegati, percorsi, immagini incollate.
// Metodi di LatexEditor, separati perché non riguardano gli altri linguaggi.
#include "LatexEditor.h"

#include "LatexContext.h"
#include "ThemeManager.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QImage>
#include <QKeyEvent>
#include <QMimeData>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {
constexpr int kEnvironmentIndicator = 12;
constexpr int kMaxFiles = 3000, kListBudgetMs = 25;

bool isEnter(int key) { return key == Qt::Key_Return || key == Qt::Key_Enter; }

struct Package {
    const char *name, *detail;
};
constexpr Package kPackages[] = {
    {"amsmath", "matematica"}, {"amssymb", "simboli matematici"}, {"amsthm", "teoremi e dimostrazioni"},
    {"mathtools", "estende amsmath"}, {"babel", "lingua del documento"}, {"inputenc", "codifica del testo"},
    {"fontenc", "codifica dei caratteri"}, {"graphicx", "immagini"}, {"hyperref", "collegamenti"},
    {"cleveref", "riferimenti con nome"}, {"geometry", "margini della pagina"}, {"xcolor", "colori"},
    {"tikz", "disegni e automi"}, {"pgfplots", "grafici"}, {"booktabs", "tabelle curate"}, {"tabularx", "tabelle a larghezza fissa"},
    {"array", "colonne delle tabelle"}, {"multirow", "celle su più righe"}, {"longtable", "tabelle su più pagine"},
    {"float", "posizione delle figure"}, {"caption", "didascalie"}, {"subcaption", "figure affiancate"},
    {"enumitem", "elenchi personalizzati"}, {"listings", "codice sorgente"}, {"minted", "codice colorato"},
    {"algorithm", "algoritmi"}, {"algpseudocode", "pseudocodice"}, {"algorithm2e", "pseudocodice"},
    {"biblatex", "bibliografia"}, {"natbib", "citazioni"}, {"csquotes", "virgolette"}, {"microtype", "tipografia"},
    {"siunitx", "unità di misura"}, {"physics", "notazione fisica"}, {"bm", "simboli in grassetto"},
    {"stmaryrd", "simboli per l'informatica"}, {"parskip", "spazio fra i paragrafi"}, {"setspace", "interlinea"},
    {"fancyhdr", "intestazioni"}, {"titlesec", "stile dei titoli"}, {"appendix", "appendici"}, {"url", "indirizzi"},
    {"lipsum", "testo di prova"}, {"lmodern", "caratteri Latin Modern"}, {"pdfpages", "include pagine PDF"},
    {"tcolorbox", "riquadri"}, {"forest", "alberi"}, {"cancel", "termini barrati"}, {"makecell", "celle"},
    {"wrapfig", "testo attorno alle figure"}, {"todonotes", "promemoria"}, {"comment", "blocchi commentati"}};
constexpr Package kClasses[] = {{"article", "articolo"}, {"report", "relazione con capitoli"}, {"book", "libro"},
    {"beamer", "presentazione"}, {"letter", "lettera"}, {"standalone", "figura singola"}, {"memoir", "libro"},
    {"scrartcl", "articolo KOMA"}, {"scrreprt", "relazione KOMA"}, {"scrbook", "libro KOMA"}, {"IEEEtran", "articoli IEEE"},
    {"exam", "esami"}, {"minimal", "minima"}};
} // namespace

// ------------------------------------------------------------------ tasti

bool LatexEditor::isLatexShortcut(int key, Qt::KeyboardModifiers mods) const
{
    return m_isLatex && !isReadOnly() && mods == Qt::ControlModifier && (key == Qt::Key_B || key == Qt::Key_I || isEnter(key));
}

bool LatexEditor::handleLatexKey(QKeyEvent *e)
{
    const int key = e->key();
    const Qt::KeyboardModifiers mods = e->modifiers() & ~(Qt::KeypadModifier | Qt::GroupSwitchModifier);
    if (!m_isLatex || isReadOnly())
        return false;
    if (isLatexShortcut(key, mods)) {
        hidePopup();
        if (isEnter(key))
            emit compileRequested();
        else
            toggleStyle(key == Qt::Key_B);
        return true;
    }
    if (mods == Qt::ControlModifier && key == Qt::Key_V)
        return pasteClipboardImage();
    if (!m_autoCloseEnabled)
        return false;
    if (mods == Qt::NoModifier && key == Qt::Key_Backspace && !hasSelectedText()) {
        const int pos = cursorPosition();
        if (pos > 0 && range(pos - 1, pos + 1) == QLatin1String("$$") && range(qMax(0, pos - 2), pos - 1) != QLatin1String("\\") &&
            !isMathAt(pos - 1)) {
            beginUndoAction();
            replaceRange(pos - 1, pos + 1, {});
            sci(SCI_GOTOPOS, pos - 1);
            endUndoAction();
            updatePopup(false);
            return true;
        }
    }
    return e->text() == QLatin1String("$") && !(mods & (Qt::ControlModifier | Qt::MetaModifier)) && typeDollar();
}

// $ si comporta come una parentesi: coppia nel testo, scavalca la chiusura, racchiude la selezione.
bool LatexEditor::typeDollar()
{
    if (hasSelectedText()) {
        const int a = int(sci(SCI_GETSELECTIONSTART)), b = int(sci(SCI_GETSELECTIONEND));
        const QString sel = range(a, b);
        if (sel.contains('\n') || sel.contains('$'))
            return false;
        beginUndoAction();
        replaceRange(a, b, '$' + sel + '$');
        sci(SCI_SETSEL, a + 1, b + 1);
        endUndoAction();
        return true;
    }
    const int pos = cursorPosition();
    const QString before = lineBeforeCursor(), next = range(pos, pos + 1);
    int slashes = 0;
    while (slashes < before.size() && before.at(before.size() - 1 - slashes) == '\\')
        ++slashes;
    if (slashes % 2 == 1) // \$ è un dollaro stampato
        return false;
    // Nel codice e nei listati un dollaro è un dollaro.
    if (LatexContext::inLiteral(QString::fromUtf8(utf8Text().left(pos))))
        return false;
    const int comment = int(LatexContext::withoutComments(before).trimmed().size());
    if (comment < before.trimmed().size())
        return false;
    if (isMathAt(pos)) {
        if (next != QLatin1String("$"))
            return false;
        sci(SCI_GOTOPOS, pos + 1);
        hidePopup();
        return true;
    }
    if (!next.isEmpty() && (next.at(0).isLetterOrNumber() || next == QLatin1String("\\") || next == QLatin1String("$")))
        return false;
    beginUndoAction();
    replaceRange(pos, pos, QStringLiteral("$$"));
    sci(SCI_GOTOPOS, pos + 1);
    endUndoAction();
    hidePopup();
    return true;
}

// Ctrl+B / Ctrl+I: applica lo stile alla selezione, lo toglie se c'è già.
void LatexEditor::toggleStyle(bool bold)
{
    const bool math = isMathAt(cursorPosition());
    const QString cmd = math ? (bold ? QStringLiteral("\\mathbf") : QStringLiteral("\\mathit"))
                             : (bold ? QStringLiteral("\\textbf") : QStringLiteral("\\textit"));
    if (!hasSelectedText()) {
        const int pos = cursorPosition(), size = int(cmd.size()) + 1;
        if (pos >= size && range(pos - size, pos + 1) == cmd + QStringLiteral("{}")) { // ripensamento: via lo stile vuoto
            endSnippet();
            beginUndoAction();
            replaceRange(pos - size, pos + 1, {});
            sci(SCI_GOTOPOS, pos - size);
            endUndoAction();
            return;
        }
        insertSnippet(pos, pos, cmd + QStringLiteral("{$1}$0"));
        return;
    }
    int a = int(sci(SCI_GETSELECTIONSTART)), b = int(sci(SCI_GETSELECTIONEND));
    const QString open = cmd + '{';
    QString sel = range(a, b), plain;
    // Lo stile si toglie solo se la sua graffa racchiude proprio la selezione, non se ne contiene solo i bordi.
    const auto encloses = [&open](const QString &s) {
        return s.startsWith(open) && LatexContext::groupEnd(s, int(open.size()) - 1) == s.size() - 1;
    };
    if (a >= open.size() && encloses(range(a - int(open.size()), b + 1))) {
        a -= int(open.size());
        b += 1;
        plain = sel;
    } else if (encloses(sel)) {
        plain = sel.mid(open.size(), sel.size() - open.size() - 1);
    }
    const bool remove = !plain.isNull();
    const QString inner = remove ? plain : sel;
    beginUndoAction();
    replaceRange(a, b, remove ? inner : open + inner + '}');
    const int start = remove ? a : a + int(open.size());
    sci(SCI_SETSEL, start, start + int(inner.toUtf8().size()));
    endUndoAction();
}

// Invio in un elenco: nuova voce; su una voce vuota, esce dall'elenco.
bool LatexEditor::continueList()
{
    static const QRegularExpression item(QStringLiteral(R"re(^([ \t]*)\\item(?![A-Za-z])[ \t]*(\[[^\]]*\])?[ \t]*)re"));
    if (hasSelectedText())
        return false;
    const int pos = cursorPosition();
    const int line = int(sci(SCI_LINEFROMPOSITION, pos)), start = int(sci(SCI_POSITIONFROMLINE, line));
    const int end = int(sci(SCI_GETLINEENDPOSITION, line));
    const QString text = range(start, end);
    const auto m = item.match(text);
    if (!m.hasMatch() || range(start, pos).size() < m.captured(1).size() + 5)
        return false;
    endSnippet();
    const bool described = !m.captured(2).isEmpty();
    if (text.size() == m.capturedLength() && (!described || m.captured(2) == QLatin1String("[]"))) {
        // Voce vuota: sparisce e il cursore va dopo \end{...}, se è lì sotto.
        beginUndoAction();
        const int next = int(sci(SCI_POSITIONFROMLINE, line + 1));
        const QString below = line + 1 < lines() ? range(next, int(sci(SCI_GETLINEENDPOSITION, line + 1))) : QString();
        if (below.trimmed().startsWith(QLatin1String("\\end{"))) {
            replaceRange(start, next, {});
            const int e = int(sci(SCI_GETLINEENDPOSITION, line));
            const QString indent = below.left(below.indexOf('\\'));
            replaceRange(e, e, '\n' + indent);
            sci(SCI_GOTOPOS, e + 1 + int(indent.size()));
        } else {
            replaceRange(start + int(m.captured(1).size()), end, {});
            sci(SCI_GOTOPOS, start + int(m.captured(1).size()));
        }
        endUndoAction();
        return true;
    }
    const QString head = '\n' + m.captured(1) + (described ? QStringLiteral("\\item[] ") : QStringLiteral("\\item "));
    int rest = pos; // gli spazi attorno al punto in cui si va a capo non servono
    while (rest < end && range(rest, rest + 1) == QLatin1String(" "))
        ++rest;
    beginUndoAction();
    replaceRange(pos, rest, head);
    sci(SCI_GOTOPOS, pos + int(head.size()) - (described ? 2 : 0));
    endUndoAction();
    return true;
}

// ------------------------------------------------------------------ ambienti collegati

// Se la selezione sta nel nome di \begin{...} o \end{...}, trova l'altro capo. Costo solo in quel caso.
LatexEditor::EnvironmentPair LatexEditor::environmentAt(int pos) const
{
    static const QRegularExpression edge(QStringLiteral(R"re(\\(begin|end)\{([^{}\n\\]*)\})re"));
    EnvironmentPair out;
    if (!m_isLatex)
        return out;
    const int line = int(sci(SCI_LINEFROMPOSITION, pos)), start = int(sci(SCI_POSITIONFROMLINE, line));
    const int lineEnd = int(sci(SCI_GETLINEENDPOSITION, line));
    if (lineEnd - start > 2000)
        return out;
    const QString text = range(start, lineEnd);
    const int col = int(range(start, pos).size());
    QRegularExpressionMatch here;
    for (auto it = edge.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        if (col >= m.capturedStart(2) && col <= m.capturedEnd(2))
            here = m;
    }
    if (!here.hasMatch() || LatexContext::withoutComments(text).at(here.capturedStart()) == ' ')
        return out;
    out.name = here.captured(2);
    out.isBegin = here.captured(1) == QLatin1String("begin");
    out.start = start + int(text.left(here.capturedStart(2)).toUtf8().size());
    // Stesso nome, annidamento rispettato. Si lavora sui byte: le posizioni sono quelle di Scintilla.
    const QByteArray all = LatexContext::withoutComments(QString::fromLatin1(utf8Text())).toLatin1();
    const QByteArray name = out.name.toUtf8(), begin = "\\begin{" + name + "}", end = "\\end{" + name + "}";
    int depth = 0;
    if (out.isBegin) {
        qsizetype at = out.start + name.size() + 1;
        while (true) {
            const qsizetype b = all.indexOf(begin, at), e = all.indexOf(end, at);
            if (e < 0)
                break;
            if (b >= 0 && b < e) {
                ++depth;
                at = b + begin.size();
            } else if (depth-- == 0) {
                out.partner = int(e) + 5;
                break;
            } else {
                at = e + end.size();
            }
        }
    } else {
        qsizetype at = out.start - 5;
        while (at > 0) {
            const qsizetype b = all.lastIndexOf(begin, at - 1), e = all.lastIndexOf(end, at - 1);
            if (b < 0)
                break;
            if (e > b) {
                ++depth;
                at = e;
            } else if (depth-- == 0) {
                out.partner = int(b) + 7;
                break;
            } else {
                at = b;
            }
        }
    }
    return out;
}

void LatexEditor::syncEnvironment(const EnvironmentPair &before, int oldLength)
{
    const int end = int(sci(SCI_GETLINEENDPOSITION, sci(SCI_LINEFROMPOSITION, before.start)));
    if (before.start > end)
        return;
    const QString rest = range(before.start, end);
    const int close = int(rest.indexOf('}'));
    const QString name = rest.left(close);
    static const QRegularExpression valid(QStringLiteral(R"re(^[^{}\\\s]*$)re"));
    if (close < 0 || name == before.name || !valid.match(name).hasMatch())
        return;
    const int partner = before.partner + (before.partner > before.start ? int(sci(SCI_GETTEXTLENGTH)) - oldLength : 0);
    const int oldBytes = int(before.name.toUtf8().size());
    if (range(partner, partner + oldBytes + 1) != before.name + '}')
        return;
    const int delta = partner < before.start ? int(name.toUtf8().size()) - oldBytes : 0;
    const int pos = cursorPosition();
    m_internalEdit = true;
    replaceRange(partner, partner + oldBytes, name);
    m_internalEdit = false;
    sci(SCI_GOTOPOS, pos + delta);
}

void LatexEditor::highlightEnvironment()
{
    if (!m_isLatex)
        return;
    const EnvironmentPair p = hasSelectedText() ? EnvironmentPair{} : environmentAt(cursorPosition());
    const QPair<int, int> now{p.partner < 0 ? -1 : p.start, p.partner};
    if (now == m_environmentRange && p.partner < 0)
        return;
    m_environmentRange = now;
    sci(SCI_SETINDICATORCURRENT, kEnvironmentIndicator);
    sci(SCI_INDICATORCLEARRANGE, 0, sci(SCI_GETTEXTLENGTH));
    if (p.partner < 0)
        return;
    const QColor c = ThemeManager::instance().palette().accentText;
    sci(SCI_INDICSETSTYLE, kEnvironmentIndicator, INDIC_ROUNDBOX);
    sci(SCI_INDICSETFORE, kEnvironmentIndicator, c.red() | (c.green() << 8) | (c.blue() << 16));
    sci(SCI_INDICSETALPHA, kEnvironmentIndicator, 45);
    const int bytes = int(p.name.toUtf8().size());
    sci(SCI_INDICATORFILLRANGE, p.start, bytes);
    sci(SCI_INDICATORFILLRANGE, p.partner, bytes);
}

// ------------------------------------------------------------------ percorsi, pacchetti, immagini

std::vector<LatexEditor::Item> LatexEditor::pathItems() const
{
    const QString cmd = m_ctx.command;
    const bool package = cmd == QLatin1String("usepackage") || cmd == QLatin1String("RequirePackage");
    const bool docClass = cmd == QLatin1String("documentclass");
    QStringList suffixes;
    bool keepSuffix = false;
    if (package)
        suffixes = {"sty"};
    else if (docClass)
        suffixes = {"cls"};
    else if (cmd == QLatin1String("includegraphics")) {
        suffixes = {"pdf", "png", "jpg", "jpeg", "eps"};
        keepSuffix = true;
    } else if (cmd == QLatin1String("bibliography") || cmd == QLatin1String("addbibresource")) {
        suffixes = {"bib"};
        keepSuffix = cmd == QLatin1String("addbibresource");
    } else if (cmd != QLatin1String("lstinputlisting"))
        suffixes = {"tex"};
    else
        keepSuffix = true;

    std::vector<Item> starts, contains;
    const auto add = [&](const QString &value, const QString &detail) {
        const bool first = value.startsWith(m_ctx.prefix, Qt::CaseInsensitive);
        if (!first && !value.contains(m_ctx.prefix, Qt::CaseInsensitive))
            return;
        Item it{m_ctx.kind, nullptr, value, {}, detail, false, false};
        (first ? starts : contains).push_back(it);
    };
    if (!m_baseDir.isEmpty()) {
        // File letti al momento: una figura appena salvata compare subito. Tempo e numero limitati.
        QElapsedTimer clock;
        clock.start();
        QStringList dirs{m_baseDir}, found;
        int seen = 0;
        while (!dirs.isEmpty() && seen < kMaxFiles && clock.elapsed() < kListBudgetMs) {
            QDirIterator it(dirs.takeFirst(), QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
            while (it.hasNext() && ++seen < kMaxFiles) {
                it.next();
                const QFileInfo fi = it.fileInfo();
                if (fi.isDir()) {
                    if (!fi.isSymLink() && fi.fileName() != QLatin1String("node_modules") && fi.fileName() != QLatin1String("build"))
                        dirs << fi.filePath();
                } else if (suffixes.isEmpty() || suffixes.contains(fi.suffix().toLower())) {
                    QString rel = QDir(m_baseDir).relativeFilePath(fi.filePath());
                    if (!keepSuffix)
                        rel.chop(fi.suffix().size() + 1);
                    found << rel;
                }
            }
        }
        found.sort(Qt::CaseInsensitive);
        for (const QString &f : found)
            add(f, {});
    }
    if (package)
        for (const Package &p : kPackages)
            add(QString::fromLatin1(p.name), QString::fromUtf8(p.detail));
    if (docClass)
        for (const Package &p : kClasses)
            add(QString::fromLatin1(p.name), QString::fromUtf8(p.detail));
    starts.insert(starts.end(), contains.begin(), contains.end());
    if (starts.size() > 60)
        starts.resize(60);
    if (starts.size() == 1 && starts[0].value == m_ctx.prefix)
        starts.clear();
    return starts;
}

bool LatexEditor::ensurePackage(const QString &package)
{
    const QString source = text();
    const int at = LatexContext::packageInsertPoint(source);
    if (at < 0)
        return false;
    if (!LatexContext::usesPackage(source, package)) {
        const QByteArray line = "\n\\usepackage{" + package.toUtf8() + "}";
        SendScintilla(SCI_INSERTTEXT, (unsigned long)source.left(at).toUtf8().size(), line.constData());
    }
    return true;
}

void LatexEditor::paste()
{
    if (!pasteClipboardImage())
        QsciScintilla::paste();
}

// Un'immagine negli appunti (schermata, foto) diventa un file accanto al documento e una figura nel testo.
bool LatexEditor::pasteClipboardImage()
{
    const QMimeData *mime = QApplication::clipboard()->mimeData();
    if (!m_isLatex || isReadOnly() || !mime || !mime->hasImage() || mime->hasText())
        return false;
    const QImage image = qvariant_cast<QImage>(mime->imageData());
    if (image.isNull())
        return false;
    const bool untitled = m_baseDir.isEmpty();
    const QDir base(untitled ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/Lesto")
                             : m_baseDir);
    const QString rel = QStringLiteral("immagini/immagine-") +
                        QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")) + QStringLiteral(".png");
    if (!base.mkpath(QStringLiteral("immagini")) || !image.save(base.filePath(rel), "PNG")) {
        emit notice(tr("Impossibile salvare l'immagine in %1").arg(QDir::toNativeSeparators(base.filePath(rel))));
        return true;
    }
    hidePopup();
    beginUndoAction();
    int a = int(sci(SCI_GETSELECTIONSTART));
    const int b = int(sci(SCI_GETSELECTIONEND)), before = int(sci(SCI_GETTEXTLENGTH));
    if (!ensurePackage(QStringLiteral("graphicx")))
        emit packageNeeded(QStringLiteral("graphicx")); // capitolo: il preambolo è nel documento principale
    const int shift = int(sci(SCI_GETTEXTLENGTH)) - before;
    a += shift;
    const QString head = range(int(sci(SCI_POSITIONFROMLINE, sci(SCI_LINEFROMPOSITION, a))), a);
    sci(SCI_GOTOPOS, a);
    insertSnippet(a, b + shift,
                  (head.trimmed().isEmpty() ? QString() : QStringLiteral("\n")) +
                      QStringLiteral("\\begin{figure}[htbp]\n\t\\centering\n\t\\includegraphics[width=0.8\\linewidth]{") +
                      (untitled ? base.filePath(rel) : rel) +
                      QStringLiteral("}\n\t\\caption{$1}\n\t\\label{fig:$2}\n\\end{figure}$0"));
    endUndoAction();
    emit notice(tr("Immagine salvata in %1").arg(QDir::toNativeSeparators(base.filePath(rel))));
    return true;
}
