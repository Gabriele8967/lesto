#include "LatexEditor.h"

#include "Clock.h"
#include "TimingLog.h"

#include <Qsci/qscilexertex.h>

#include <QFontDatabase>
#include <QJsonObject>
#include <QKeyEvent>
#include <QScrollBar>

#include <algorithm>
#include <set>

namespace {
constexpr int kErrorIndicator = 8;
constexpr int kErrorMarker = 1;

QString snippetPreview(const QString &snippet)
{
    QString out;
    for (int i = 0; i < snippet.size(); ++i) {
        QChar c = snippet.at(i);
        if (c == '$' && i + 1 < snippet.size() && snippet.at(i + 1).isDigit()) {
            ++i;
            continue;
        }
        if (c == '\n') {
            out += QStringLiteral(" … ");
            continue;
        }
        if (c == '\t')
            continue;
        out += c;
    }
    return out.simplified();
}
} // namespace

// ------------------------------------------------------------------ popup

CompletionPopup::CompletionPopup(LatexEditor *editor) : QListWidget(editor->viewport()), m_editor(editor)
{
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setUniformItemSizes(true);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::Box);
    setStyleSheet("QListWidget { background: #ffffff; border: 1px solid #9aa0a6; }"
                  "QListWidget::item { padding: 2px 6px; color: #202124; }"
                  "QListWidget::item:selected { background: #1a73e8; color: white; }");
    hide();
    connect(this, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        setCurrentItem(it);
        m_editor->acceptCompletion();
    });
}

void CompletionPopup::paintEvent(QPaintEvent *e)
{
    QListWidget::paintEvent(e);
    if (m_editor->m_completionKeyTime >= 0) {
        const double ms = Clock::nowMs() - m_editor->m_completionKeyTime;
        m_editor->m_completionKeyTime = -1;
        m_editor->m_completionLatencies.push_back(ms);
        TimingLog::instance().record("completion", {{"ms", ms}, {"items", count()}, {"tag", m_editor->m_latencyTag}});
    }
}

// ------------------------------------------------------------------ editor

LatexEditor::LatexEditor(QWidget *parent) : QsciScintilla(parent)
{
    setUtf8(true);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSize(11);
    auto *lexer = new QsciLexerTeX(this);
    lexer->setDefaultFont(mono);
    lexer->setFont(mono);
    setLexer(lexer);
    setFont(mono);

    setMarginType(0, QsciScintilla::NumberMargin);
    setMarginWidth(0, QStringLiteral("00000"));
    setMarginWidth(1, 12);
    setMarginSensitivity(1, false);
    setWrapMode(QsciScintilla::WrapWord);
    setWrapIndentMode(QsciScintilla::WrapIndentSame);
    setCaretLineVisible(true);
    setCaretLineBackgroundColor(QColor(0xf3, 0xf6, 0xfb));
    setBraceMatching(QsciScintilla::SloppyBraceMatch);
    setAutoIndent(true);
    setIndentationsUseTabs(false);
    setIndentationWidth(2);
    setTabWidth(2);
    setAutoCompletionSource(QsciScintilla::AcsNone);
    setEolMode(QsciScintilla::EolUnix);
    setScrollWidthTracking(true);

    indicatorDefine(QsciScintilla::SquiggleIndicator, kErrorIndicator);
    setIndicatorForegroundColor(QColor(0xd9, 0x30, 0x25), kErrorIndicator);
    markerDefine(QsciScintilla::RightTriangle, kErrorMarker);
    setMarkerBackgroundColor(QColor(0xd9, 0x30, 0x25), kErrorMarker);
    setMarkerForegroundColor(QColor(0xd9, 0x30, 0x25), kErrorMarker);

    m_popup = new CompletionPopup(this);

    connect(this, &QsciScintillaBase::SCN_MODIFIED, this, &LatexEditor::onModified);
    connect(this, &QsciScintillaBase::SCN_UPDATEUI, this, &LatexEditor::onUpdateUi);
    connect(this, &QsciScintilla::textChanged, this, [this] { emit revisionChanged(++m_rev); });
}

QByteArray LatexEditor::utf8Text() const
{
    const long len = sci(SCI_GETTEXTLENGTH);
    QByteArray buf(len + 1, Qt::Uninitialized);
    SendScintilla(SCI_GETTEXT, (unsigned long)(len + 1), (void *)buf.data());
    buf.resize(len);
    return buf;
}

int LatexEditor::cursorPosition() const
{
    return int(sci(SCI_GETCURRENTPOS));
}

QString LatexEditor::range(int a, int b) const
{
    a = qMax(0, a);
    b = qMin(b, int(sci(SCI_GETLENGTH)));
    if (b <= a)
        return {};
    return text(a, b);
}

void LatexEditor::replaceRange(int a, int b, const QString &t)
{
    const QByteArray u = t.toUtf8();
    sci(SCI_SETTARGETSTART, a);
    sci(SCI_SETTARGETEND, b);
    SendScintilla(SCI_REPLACETARGET, uintptr_t(u.size()), u.constData());
}

QString LatexEditor::lineBeforeCursor() const
{
    const int pos = cursorPosition();
    const int line = int(sci(SCI_LINEFROMPOSITION, pos));
    const int start = int(sci(SCI_POSITIONFROMLINE, line));
    return range(start, pos);
}

QString LatexEditor::lineIndent() const
{
    const QString l = lineBeforeCursor();
    int i = 0;
    while (i < l.size() && (l.at(i) == ' ' || l.at(i) == '\t'))
        ++i;
    return l.left(i);
}

void LatexEditor::resetLatencies()
{
    m_keyLatencies.clear();
    m_completionLatencies.clear();
}

// ------------------------------------------------------------------ eventi

void LatexEditor::keyPressEvent(QKeyEvent *e)
{
    const int key = e->key();
    const Qt::KeyboardModifiers mods = e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    const bool printable = !e->text().isEmpty() && e->text().at(0).isPrint() && !mods;
    const bool editing = printable || key == Qt::Key_Backspace || key == Qt::Key_Delete || key == Qt::Key_Return ||
                         key == Qt::Key_Enter || key == Qt::Key_Tab || key == Qt::Key_Backtab;
    if (editing)
        m_keyTime = Clock::nowMs();

    if (m_popup->isVisible()) {
        switch (key) {
        case Qt::Key_Up:
        case Qt::Key_Down:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown: {
            const int n = m_popup->count();
            int row = m_popup->currentRow();
            const int page = 8;
            if (key == Qt::Key_Up)
                row = (row - 1 + n) % n;
            else if (key == Qt::Key_Down)
                row = (row + 1) % n;
            else if (key == Qt::Key_PageUp)
                row = qMax(0, row - page);
            else
                row = qMin(n - 1, row + page);
            m_popup->setCurrentRow(row);
            return;
        }
        case Qt::Key_Tab:
            if (!mods && !(e->modifiers() & Qt::ShiftModifier)) {
                acceptCompletion();
                return;
            }
            break;
        case Qt::Key_Escape:
            hidePopup();
            return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            hidePopup();
            break;
        default:
            break;
        }
    }

    if (!m_fields.empty()) {
        if (key == Qt::Key_Tab && !mods && !(e->modifiers() & Qt::ShiftModifier)) {
            selectField(m_navIndex + 1);
            return;
        }
        if (key == Qt::Key_Backtab || (key == Qt::Key_Tab && (e->modifiers() & Qt::ShiftModifier))) {
            selectField(qMax(0, m_navIndex - 1));
            return;
        }
        if (key == Qt::Key_Escape) {
            endSnippet();
            return;
        }
        if (handleMirroredEdit(e)) {
            updatePopup();
            return;
        }
    }

    QsciScintilla::keyPressEvent(e);

    if (printable || key == Qt::Key_Backspace || key == Qt::Key_Delete) {
        // '{' apre l'elenco solo dopo \ref, \cite, \begin; uno spazio o '}' lo chiude.
        updatePopup();
    } else if (m_popup->isVisible() && key != Qt::Key_Shift && key != Qt::Key_Control && key != Qt::Key_Alt) {
        hidePopup();
    }
}

void LatexEditor::paintEvent(QPaintEvent *e)
{
    QsciScintilla::paintEvent(e);
    if (m_keyTime >= 0) {
        const double ms = Clock::nowMs() - m_keyTime;
        m_keyTime = -1;
        m_keyLatencies.push_back(ms);
        TimingLog::instance().record("keystroke", {{"ms", ms}, {"tag", m_latencyTag}});
    }
}

void LatexEditor::focusOutEvent(QFocusEvent *e)
{
    hidePopup();
    QsciScintilla::focusOutEvent(e);
}

void LatexEditor::mousePressEvent(QMouseEvent *e)
{
    hidePopup();
    QsciScintilla::mousePressEvent(e);
}

bool LatexEditor::focusNextPrevChild(bool)
{
    return false; // Tab appartiene all'editor
}

// ------------------------------------------------------------------ campi dei modelli

void LatexEditor::onModified(int pos, int type, const char *, int length, int, int, int, int, int, int)
{
    if (m_fields.empty())
        return;
    if ((type & (SC_PERFORMED_UNDO | SC_PERFORMED_REDO)) && !m_internalEdit) {
        m_fields.clear(); // un annullamento chiude il modello
        return;
    }
    if (type & SC_MOD_INSERTTEXT) {
        for (Field &f : m_fields) {
            if (pos < f.start) {
                f.start += length;
                f.end += length;
            } else if (pos <= f.end) {
                f.end += length;
            }
        }
    } else if (type & SC_MOD_DELETETEXT) {
        auto map = [pos, length](int x) { return x <= pos ? x : (x >= pos + length ? x - length : pos); };
        for (Field &f : m_fields) {
            f.start = map(f.start);
            f.end = map(f.end);
        }
    }
}

void LatexEditor::onUpdateUi(int updated)
{
    if (!(updated & SC_UPDATE_SELECTION) || m_fields.empty())
        return;
    const int pos = cursorPosition();
    for (const Field &f : m_fields) {
        if (f.number == -1 && (pos < f.start || pos > f.end)) {
            endSnippet();
            return;
        }
    }
}

std::vector<int> LatexEditor::navOrder() const
{
    std::set<int> nums;
    bool hasExit = false;
    for (const Field &f : m_fields) {
        if (f.number > 0)
            nums.insert(f.number);
        else if (f.number == 0)
            hasExit = true;
    }
    std::vector<int> order(nums.begin(), nums.end());
    if (hasExit)
        order.push_back(0);
    return order;
}

void LatexEditor::selectField(int navIndex)
{
    const std::vector<int> order = navOrder();
    if (order.empty()) {
        endSnippet();
        return;
    }
    if (navIndex >= int(order.size())) {
        // oltre l'ultimo campo: fine del modello
        int end = 0;
        for (const Field &f : m_fields)
            if (f.number == -1)
                end = f.end;
        endSnippet();
        sci(SCI_GOTOPOS, end);
        return;
    }
    m_navIndex = navIndex;
    const int number = order[navIndex];
    const Field *target = nullptr;
    for (const Field &f : m_fields)
        if (f.number == number && (!target || f.start < target->start))
            target = &f;
    if (!target)
        return;
    if (number == 0) {
        const int p = target->start;
        endSnippet();
        sci(SCI_GOTOPOS, p);
        return;
    }
    sci(SCI_SETSEL, target->start, target->end);
}

int LatexEditor::currentFieldIndex() const
{
    const std::vector<int> order = navOrder();
    if (m_navIndex < 0 || m_navIndex >= int(order.size()))
        return -1;
    const int number = order[m_navIndex];
    int best = -1;
    for (int i = 0; i < int(m_fields.size()); ++i)
        if (m_fields[i].number == number && (best < 0 || m_fields[i].start < m_fields[best].start))
            best = i;
    if (best < 0)
        return -1;
    const int caret = cursorPosition();
    const int anchor = int(sci(SCI_GETANCHOR));
    const int a = qMin(caret, anchor), b = qMax(caret, anchor);
    if (a < m_fields[best].start || b > m_fields[best].end)
        return -1;
    return best;
}

bool LatexEditor::handleMirroredEdit(QKeyEvent *e)
{
    const int idx = currentFieldIndex();
    if (idx < 0)
        return false;
    const int number = m_fields[idx].number;
    if (number <= 0)
        return false;
    int copies = 0;
    for (const Field &f : m_fields)
        copies += f.number == number;
    if (copies < 2)
        return false;
    if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;

    const Field primary = m_fields[idx];
    const int caret = cursorPosition();
    const int anchor = int(sci(SCI_GETANCHOR));
    int ca = qMin(caret, anchor) - primary.start;
    int cb = qMax(caret, anchor) - primary.start;
    const QByteArray current = range(primary.start, primary.end).toUtf8();
    QByteArray insert;
    if (e->key() == Qt::Key_Backspace) {
        if (ca == cb) {
            if (ca == 0)
                return true; // non si esce dal campo cancellando
            ca = int(sci(SCI_POSITIONBEFORE, primary.start + ca)) - primary.start;
        }
    } else if (e->key() == Qt::Key_Delete) {
        if (ca == cb) {
            if (cb >= current.size())
                return true;
            cb = int(sci(SCI_POSITIONAFTER, primary.start + cb)) - primary.start;
        }
    } else {
        const QString t = e->text();
        if (t.isEmpty() || !t.at(0).isPrint())
            return false;
        for (QChar c : t)
            if (c == '{' || c == '}' || c == '\\' || c.isSpace())
                return false;
        insert = t.toUtf8();
    }
    const QByteArray updated = current.left(ca) + insert + current.mid(cb);

    // Aggiorna tutte le copie in un'unica operazione annullabile, dalla più lontana.
    std::vector<int> targets;
    for (int i = 0; i < int(m_fields.size()); ++i)
        if (m_fields[i].number == number)
            targets.push_back(i);
    std::sort(targets.begin(), targets.end(), [this](int a, int b) { return m_fields[a].start > m_fields[b].start; });
    m_internalEdit = true;
    beginUndoAction();
    for (int i : targets) {
        const Field f = m_fields[i];
        replaceRange(f.start, f.end, QString::fromUtf8(updated));
        m_fields[i].start = f.start;
        m_fields[i].end = f.start + int(updated.size());
    }
    endUndoAction();
    m_internalEdit = false;
    int primaryStart = primary.start;
    for (int i : targets)
        primaryStart = qMin(primaryStart, m_fields[i].start);
    sci(SCI_GOTOPOS, primaryStart + ca + int(insert.size()));
    return true;
}

void LatexEditor::endSnippet()
{
    m_fields.clear();
    m_navIndex = 0;
}

void LatexEditor::insertSnippet(int from, int to, const QString &snippet)
{
    endSnippet();
    const ExpandedSnippet ex = expandSnippet(snippet, lineIndent());
    m_internalEdit = true;
    beginUndoAction();
    replaceRange(from, to, ex.text);
    endUndoAction();
    m_internalEdit = false;

    const int total = int(ex.text.toUtf8().size());
    std::vector<Field> fields;
    for (const SnippetField &f : ex.fields) {
        const int at = from + int(ex.text.left(f.start).toUtf8().size());
        fields.push_back({f.number, at, at});
    }
    bool onlyExit = std::all_of(fields.begin(), fields.end(), [](const Field &f) { return f.number == 0; });
    if (fields.empty() || onlyExit) {
        sci(SCI_GOTOPOS, fields.empty() ? from + total : fields.front().start);
        return;
    }
    fields.push_back({-1, from, from + total});
    m_fields = fields;
    m_navIndex = 0;
    selectField(0);
}

// ------------------------------------------------------------------ completamento

bool LatexEditor::completionVisible() const
{
    return m_popup->isVisible();
}

QStringList LatexEditor::completionItems() const
{
    QStringList out;
    for (const Item &it : m_items)
        out << (it.entry ? it.entry->trigger : it.value);
    return out;
}

void LatexEditor::hidePopup()
{
    m_popup->hide();
    m_items.clear();
    m_completionKeyTime = -1;
}

void LatexEditor::updatePopup()
{
    // Nessuna selezione estesa: il completamento lavora sul cursore.
    if (sci(SCI_GETCURRENTPOS) != sci(SCI_GETANCHOR)) {
        hidePopup();
        return;
    }
    m_ctx = LatexContext::detect(lineBeforeCursor());
    if (m_ctx.kind == LatexContext::Kind::None) {
        hidePopup();
        return;
    }
    const int pos = cursorPosition();
    std::vector<Item> items;
    QStringList labels;
    bool math = false;
    const auto &index = CompletionIndex::instance();
    switch (m_ctx.kind) {
    case LatexContext::Kind::Command: {
        math = LatexContext::isMathMode(range(qMax(0, pos - 4000), pos));
        for (const CompletionEntry *e : index.commands(m_ctx.prefix, math))
            items.push_back({m_ctx.kind, e, {}});
        // Comando già completo e senza argomenti: niente elenco.
        if (items.size() == 1 && items[0].entry->trigger == m_ctx.prefix && items[0].entry->snippet == m_ctx.prefix)
            items.clear();
        break;
    }
    case LatexContext::Kind::Environment:
        for (const CompletionEntry *e : index.environments(m_ctx.prefix))
            items.push_back({m_ctx.kind, e, {}});
        break;
    case LatexContext::Kind::Label:
        if (m_labelsRev != m_rev) {
            m_labels = LatexContext::labels(text());
            m_labelsRev = m_rev;
        }
        labels = m_labels;
        [[fallthrough]];
    case LatexContext::Kind::Citation: {
        const QStringList &source = m_ctx.kind == LatexContext::Kind::Label ? labels : m_bibKeys;
        QStringList starts, contains;
        for (const QString &v : source) {
            if (v.startsWith(m_ctx.prefix, Qt::CaseInsensitive))
                starts << v;
            else if (v.contains(m_ctx.prefix, Qt::CaseInsensitive))
                contains << v;
        }
        for (const QString &v : starts + contains)
            items.push_back({m_ctx.kind, nullptr, v});
        if (items.size() > 60)
            items.resize(60);
        break;
    }
    case LatexContext::Kind::None:
        break;
    }
    if (items.empty()) {
        hidePopup();
        return;
    }
    m_items = std::move(items);

    m_popup->setUpdatesEnabled(false);
    m_popup->clear();
    for (const Item &it : m_items) {
        QString label;
        if (it.entry) {
            label = it.kind == LatexContext::Kind::Command ? snippetPreview(it.entry->snippet) : it.entry->trigger;
            label += QStringLiteral("   ") + it.entry->detail;
            if (!it.entry->package.isEmpty())
                label += QStringLiteral(" · richiede ") + it.entry->package;
            if (it.entry->mathOnly && !math && it.kind == LatexContext::Kind::Command)
                label += QStringLiteral(" · solo in matematica");
        } else {
            label = it.value;
        }
        m_popup->addItem(label);
    }
    m_popup->setCurrentRow(0);
    m_popup->setUpdatesEnabled(true);

    // Posizione: sotto l'inizio del prefisso, dentro la vista.
    const int startPos = pos - int(m_ctx.prefix.toUtf8().size());
    const int x = int(sci(SCI_POINTXFROMPOSITION, 0, startPos));
    const int y = int(sci(SCI_POINTYFROMPOSITION, 0, pos));
    const int lineH = int(sci(SCI_TEXTHEIGHT, sci(SCI_LINEFROMPOSITION, pos)));
    const int rowH = qMax(18, m_popup->sizeHintForRow(0));
    const int rows = qMin(8, m_popup->count());
    const int w = qMin(viewport()->width() - 8, qMax(320, m_popup->sizeHintForColumn(0) + 24));
    const int h = rows * rowH + 2 * m_popup->frameWidth() + 2;
    int px = qBound(4, x, qMax(4, viewport()->width() - w - 4));
    int py = y + lineH;
    if (py + h > viewport()->height() && y - h > 0)
        py = y - h;
    m_popup->setGeometry(px, py, w, h);
    m_popup->show();
    m_popup->raise();
    m_popup->viewport()->update();
    if (m_keyTime >= 0)
        m_completionKeyTime = m_keyTime;
}

void LatexEditor::acceptCompletion()
{
    const int row = m_popup->currentRow();
    if (row < 0 || row >= int(m_items.size())) {
        hidePopup();
        return;
    }
    const Item item = m_items[row];
    const LatexContext::Completion ctx = m_ctx;
    hidePopup();
    const int pos = cursorPosition();
    const int from = pos - int(ctx.prefix.toUtf8().size());

    switch (item.kind) {
    case LatexContext::Kind::Command: {
        const bool math = LatexContext::isMathMode(range(qMax(0, from - 4000), from));
        QString snip = item.entry->snippet;
        if (item.entry->mathOnly && !math)
            snip = item.entry->trigger; // fuori dalla matematica: solo il nome del comando
        insertSnippet(from, pos, snip);
        updatePopup(); // \begin{, \cite{, \ref{ aprono subito l'elenco successivo
        break;
    }
    case LatexContext::Kind::Environment: {
        const QString env = item.entry->trigger;
        const QString body = CompletionIndex::instance().environmentBody(env);
        // Dentro il modello di \begin: ricostruisce l'intero ambiente con il corpo adatto.
        const int fi = currentFieldIndex();
        const Field *span = nullptr;
        for (const Field &f : m_fields)
            if (f.number == -1)
                span = &f;
        if (fi >= 0 && span && range(span->start, span->start + 7) == QLatin1String("\\begin{")) {
            const int s = span->start, e = span->end;
            insertSnippet(s, e, "\\begin{" + env + "}\n\t" + body + "\n\\end{" + env + "}");
            break;
        }
        const int lineEnd = int(sci(SCI_GETLINEENDPOSITION, sci(SCI_LINEFROMPOSITION, pos)));
        const QString after = range(pos, lineEnd);
        const bool isBegin = lineBeforeCursor().endsWith("\\begin{" + ctx.prefix);
        if (isBegin && after.trimmed().isEmpty()) {
            insertSnippet(from, lineEnd, env + "}\n\t" + body + "\n\\end{" + env + "}");
        } else {
            const bool closing = after.startsWith('}');
            insertSnippet(from, pos + (closing ? 1 : 0), env + "}$0");
        }
        break;
    }
    case LatexContext::Kind::Label:
    case LatexContext::Kind::Citation: {
        const bool closing = range(pos, pos + 1) == QLatin1String("}");
        endSnippet();
        insertSnippet(from, pos + (closing ? 1 : 0), item.value + "}$0");
        break;
    }
    case LatexContext::Kind::None:
        break;
    }
}

// ------------------------------------------------------------------ errori

void LatexEditor::showError(int line, const QString &)
{
    clearErrors();
    if (line <= 0 || line > lines())
        return;
    const int l = line - 1;
    const int start = int(sci(SCI_POSITIONFROMLINE, l));
    const int end = int(sci(SCI_GETLINEENDPOSITION, l));
    sci(SCI_SETINDICATORCURRENT, kErrorIndicator);
    sci(SCI_INDICATORFILLRANGE, start, qMax(1, end - start));
    markerAdd(l, kErrorMarker);
}

void LatexEditor::clearErrors()
{
    sci(SCI_SETINDICATORCURRENT, kErrorIndicator);
    sci(SCI_INDICATORCLEARRANGE, 0, sci(SCI_GETLENGTH));
    markerDeleteAll(kErrorMarker);
}

void LatexEditor::goToLine(int line)
{
    if (line <= 0)
        return;
    setCursorPosition(line - 1, 0);
    ensureLineVisible(line - 1);
    setFocus();
}
