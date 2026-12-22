#include "LatexEditor.h"

#include "SpellChecker.h"

#include <QAction>
#include <QPointer>
#include <QMenu>
#include <QContextMenuEvent>
#include <QLabel>

#include "AutoIndent.h"
#include "Clock.h"
#include "CodeLexer.h"
#include "ThemeManager.h"
#include "TimingLog.h"
#include "WordWrapCoordinator.h"

#include <Qsci/qscicommand.h>
#include <Qsci/qscicommandset.h>

#include <QAccessible>
#include <QAccessibleWidget>
#include <QFontDatabase>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QToolTip>

#include <algorithm>
#include <set>

namespace {
constexpr int kErrorIndicator = 8;
constexpr int kWarningIndicator = 9;
constexpr int kFindAllIndicator = 10;
constexpr int kFindCurrentIndicator = 11;
constexpr int kErrorMarker = 1;
constexpr int kWarningMarker = 2;
constexpr int kMaxLatencySamples = 4096;
constexpr int kMaxLineAutoIndentBytes = 8192;
constexpr int kMaxLineBeforeCursorBytes = 512;
constexpr int kDocWordsWindowRadiusBytes = 32768;
constexpr double kDocWordsThrottleMs = 500.0;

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

bool isIdentChar(QChar c)
{
    return c.isLetterOrNumber() || c == '_';
}

// QScintilla's built-in QsciAccessibleScintillaBase calls SCI_COUNTCHARACTERS(0, pos)
// in O(N) on every SCN_UPDATEUI / paintEvent (~37 ms/frame near EOF of a 10 MB file).
// Providing a lightweight O(1) QAccessibleWidget for LatexEditor avoids that scan while
// keeping the widget accessible with EditableText role.
QAccessibleInterface *fastLatexEditorAccessibleFactory(const QString &classname, QObject *object)
{
    if (classname == QLatin1String("LatexEditor") && object && object->isWidgetType())
        return new QAccessibleWidget(static_cast<QWidget *>(object), QAccessible::EditableText);
    return nullptr;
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
    applyTheme();
    hide();
    connect(this, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        setCurrentItem(it);
        m_editor->acceptCompletion();
    });
}

void CompletionPopup::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    setStyleSheet(QStringLiteral(
                      "QListWidget { background: %1; border: 1px solid %2; color: %3; }"
                      "QListWidget::item { padding: 2px 6px; color: %3; }"
                      "QListWidget::item:selected { background: %4; color: %5; }")
                      .arg(p.surfaceBg.name(), p.border.name(), p.fg.name(), p.accentBg.name(), p.accentFg.name()));
}

void CompletionPopup::paintEvent(QPaintEvent *e)
{
    QListWidget::paintEvent(e);
    if (m_editor->m_completionKeyTime >= 0) {
        const double ms = Clock::nowMs() - m_editor->m_completionKeyTime;
        m_editor->m_completionKeyTime = -1;
        if (m_editor->m_completionLatencies.size() >= kMaxLatencySamples)
            m_editor->m_completionLatencies.erase(m_editor->m_completionLatencies.begin(),
                                                  m_editor->m_completionLatencies.begin() + kMaxLatencySamples / 2);
        m_editor->m_completionLatencies.push_back(ms);
        TimingLog::instance().record("completion", {{"ms", ms}, {"items", count()}, {"tag", m_editor->m_latencyTag}});
    }
}

// ------------------------------------------------------------------ editor

LatexEditor::LatexEditor(QWidget *parent) : QsciScintilla(parent)
{
    static const bool a11yInstalled = [] {
        QAccessible::installFactory(fastLatexEditorAccessibleFactory);
        return true;
    }();
    Q_UNUSED(a11yInstalled);

    setUtf8(true);
    m_monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_monoFont.setPointSize(11);
    setFont(m_monoFont);

    setMarginType(0, QsciScintilla::NumberMargin);
    setMarginWidth(0, QStringLiteral("00000"));
    setMarginWidth(1, 14);
    setMarginSensitivity(1, false);
    setCaretLineVisible(true);
    setBraceMatching(QsciScintilla::SloppyBraceMatch);
    // Disabilita l'auto-indentazione integrata di QScintilla (che copre solo C/Python):
    // tutta l'indentazione è gestita dal modulo AutoIndent guidato dal profilo linguaggio.
    setAutoIndent(false);
    setIndentationsUseTabs(false);
    setAutoCompletionSource(QsciScintilla::AcsNone);
    setEolMode(QsciScintilla::EolUnix);
    // La barra orizzontale compare solo quando una riga supera davvero la finestra.
    setScrollWidth(1);
    setScrollWidthTracking(true);
    // Ottimizzazione layout e styling differito per file grandi (10.000 righe, righe 100 KB, Alt+Z rapido).
    sci(SCI_SETLAYOUTCACHE, SC_CACHE_PAGE);
    sci(SCI_SETIDLESTYLING, SC_IDLESTYLING_ALL);

    // d1.sh: rimuove TUTTE le scorciatoie predefinite di QScintilla in conflitto con Lesto
    // (es. Ctrl+L = LineCut, Ctrl+Shift+L = LineDelete, Ctrl+D, Ctrl+T, Ctrl+U, Ctrl+/, Ctrl+\,
    // Ctrl+P, Ctrl+B, Ctrl+J, Ctrl+N, Ctrl+O, Ctrl+S, Ctrl+W, Ctrl+Q, Ctrl+E, Ctrl+Tab, F5/F6).
    if (QsciCommandSet *cmds = standardCommands()) {
        static const QSet<int> blockedKeys{
            QKeyCombination(Qt::ControlModifier, Qt::Key_L).toCombined(),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_L).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_D).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_T).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_U).toCombined(),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_U).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_Slash).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_Backslash).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_P).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_B).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_J).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_N).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_O).toCombined(),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_O).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_S).toCombined(),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_S).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_W).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_Q).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_E).toCombined(),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_E).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_F).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_G).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_H).toCombined(),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_F).toCombined(),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_G).toCombined(),
            QKeyCombination(Qt::ControlModifier, Qt::Key_Tab).toCombined(),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_Tab).toCombined(),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_Backtab).toCombined(),
            int(Qt::Key_F3),
            QKeyCombination(Qt::ShiftModifier, Qt::Key_F3).toCombined(),
            int(Qt::Key_F5),
            QKeyCombination(Qt::ShiftModifier, Qt::Key_F5).toCombined(),
            int(Qt::Key_F6),
        };
        for (QsciCommand *cmd : cmds->commands()) {
            if (!cmd)
                continue;
            const auto cid = cmd->command();
            const bool destructiveScintillaDefault =
                (cid == QsciCommand::LineCut || cid == QsciCommand::LineDelete ||
                 cid == QsciCommand::LineTranspose || cid == QsciCommand::SelectionDuplicate ||
                 cid == QsciCommand::SelectionLowerCase || cid == QsciCommand::SelectionUpperCase);
            if (destructiveScintillaDefault || blockedKeys.contains(cmd->key()))
                cmd->setKey(0);
            if (destructiveScintillaDefault || blockedKeys.contains(cmd->alternateKey()))
                cmd->setAlternateKey(0);
        }
    }
    // Pulisce anche la tabella interna Scintilla per i tasti Ctrl+lettera/simbolo di Lesto
    for (int ch : {'L', 'D', 'T', 'U', 'P', 'B', 'J', 'N', 'O', 'S', 'W', 'Q', 'E', 'F', 'G', 'H', '/', '\\'}) {
        sci(SCI_CLEARCMDKEY, (SCMOD_CTRL << 16) | ch);
        sci(SCI_CLEARCMDKEY, ((SCMOD_CTRL | SCMOD_SHIFT) << 16) | ch);
    }
    sci(SCI_CLEARCMDKEY, (SCMOD_ALT << 16) | 'Z');

    m_autoCloseEnabled = QSettings().value(QStringLiteral("editor/autoClose"), true).toBool();

    indicatorDefine(QsciScintilla::SquiggleIndicator, kErrorIndicator);
    indicatorDefine(QsciScintilla::SquiggleIndicator, kWarningIndicator);
    indicatorDefine(QsciScintilla::StraightBoxIndicator, kFindAllIndicator);
    indicatorDefine(QsciScintilla::StraightBoxIndicator, kFindCurrentIndicator);
    sci(SCI_INDICSETUNDER, kFindAllIndicator, 1);
    sci(SCI_INDICSETUNDER, kFindCurrentIndicator, 1);
    markerDefine(QsciScintilla::RightTriangle, kErrorMarker);
    markerDefine(QsciScintilla::Circle, kWarningMarker);

    m_popup = new CompletionPopup(this);

    setLanguage(QStringLiteral("latex"));

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &LatexEditor::applyTheme);
    connect(this, &QsciScintillaBase::SCN_MODIFIED, this, &LatexEditor::onModified);
    connect(this, &QsciScintillaBase::SCN_UPDATEUI, this, &LatexEditor::onUpdateUi);
    connect(this, &QsciScintilla::textChanged, this, [this] {
        emit revisionChanged(++m_rev);
        if (m_emptyHint)
            updateEmptyHint();
    });

    // Dwell per diagnostica / hover LSP
    sci(SCI_SETMOUSEDWELLTIME, 450);
    connect(this, &QsciScintillaBase::SCN_DWELLSTART, this, [this](int pos, int x, int y) {
        if (pos < 0)
            return;
        const int line0 = int(sci(SCI_LINEFROMPOSITION, pos));
        const int lineStart = int(sci(SCI_POSITIONFROMLINE, line0));
        const int byteCol = pos - lineStart;
        QStringList msgs;
        for (const EditorDiagnostic &d : m_diagnostics) {
            if (d.line == line0 + 1)
                msgs << d.message;
        }
        if (!msgs.isEmpty()) {
            QToolTip::showText(viewport()->mapToGlobal(QPoint(x, y)), msgs.join('\n'), this);
            return;
        }
        emit hoverRequested(line0, byteCol, viewport()->mapToGlobal(QPoint(x, y)));
    });
    connect(this, &QsciScintillaBase::SCN_DWELLEND, this, [](int, int, int) { QToolTip::hideText(); });
}

void LatexEditor::setLanguage(const QString &langId)
{
    const LanguageProfile *prof = LanguageRegistry::instance().findById(langId);
    if (!prof)
        prof = LanguageRegistry::instance().findById(QStringLiteral("text"));
    m_langId = prof ? prof->id : QStringLiteral("text");
    m_isLatex = prof && prof->isLatex;

    QsciLexer *oldLexer = lexer();
    QsciLexer *newLexer = prof ? CodeLexer::createForProfile(*prof, this) : nullptr;
    if (newLexer)
        CodeLexer::applyTheme(newLexer, ThemeManager::instance().palette(), m_monoFont);
    setLexer(newLexer);
    delete oldLexer;

    // Impostazioni di a capo automatico ricordate per linguaggio (partendo dai valori predefiniti)
    setWrapIndentMode(QsciScintilla::WrapIndentSame);
    setWordWrapEnabled(savedWordWrapForLanguage(m_langId));

    IndentStyle st;
    if (prof) {
        st.useTabs = prof->indent.useTabs;
        st.tabWidth = qBound(1, prof->indent.tabWidth, 16);
    }
    setIndentStyle(st);

    hidePopup();
    endSnippet();
    applyTheme();
}

void LatexEditor::setIndentStyle(const IndentStyle &style)
{
    m_indentStyle = style;
    m_indentStyle.tabWidth = qBound(1, m_indentStyle.tabWidth, 16);
    setIndentationsUseTabs(m_indentStyle.useTabs);
    setIndentationWidth(m_indentStyle.tabWidth);
    setTabWidth(m_indentStyle.tabWidth);
}

void LatexEditor::setAutoCloseEnabled(bool enabled)
{
    m_autoCloseEnabled = enabled;
}

bool LatexEditor::defaultWordWrapForLanguage(const QString &langId)
{
    return WordWrapCoordinator::defaultForLanguage(langId);
}

bool LatexEditor::savedWordWrapForLanguage(const QString &langId)
{
    return WordWrapCoordinator::savedForLanguage(langId);
}

void LatexEditor::flushSavedWordWrapPreferences()
{
    WordWrapCoordinator::flushPreferences();
}

void LatexEditor::setSavedWordWrapForLanguage(const QString &langId, bool enabled)
{
    WordWrapCoordinator::setSavedForLanguage(langId, enabled);
}

void LatexEditor::setWordWrapEnabled(bool enabled)
{
    const QsciScintilla::WrapMode target = enabled ? QsciScintilla::WrapWord : QsciScintilla::WrapNone;
    m_wordWrapEnabled = enabled;
    if (wrapMode() == target)
        return;

    // Preserva prima riga logica visibile, ancora, cursore e direzione della selezione (x2.sh).
    const int topDocLine = firstVisibleDocLine();
    const long anchorPos = sci(SCI_GETANCHOR);
    const long caretPos = sci(SCI_GETCURRENTPOS);

    setUpdatesEnabled(false);
    setWrapMode(target);
    setWrapIndentMode(QsciScintilla::WrapIndentSame);
    sci(SCI_SETSEL, anchorPos, caretPos);
    scrollToDocLine(topDocLine);
    if (!enabled)
        sci(SCI_SETXOFFSET, 0);
    setUpdatesEnabled(true);
    viewport()->update();
}

void LatexEditor::toggleComment()
{
    const LanguageProfile *prof = LanguageRegistry::instance().findById(m_langId);
    if (!prof)
        return;

    int lineFrom = 0, idxFrom = 0, lineTo = 0, idxTo = 0;
    const bool hasSel = hasSelectedText();
    if (hasSel) {
        getSelection(&lineFrom, &idxFrom, &lineTo, &idxTo);
        if (lineTo > lineFrom && idxTo == 0)
            --lineTo;
    } else {
        getCursorPosition(&lineFrom, &idxFrom);
        lineTo = lineFrom;
    }

    QStringList lines;
    lines.reserve(lineTo - lineFrom + 1);
    for (int ln = lineFrom; ln <= lineTo; ++ln) {
        QString s = text(ln);
        while (s.endsWith('\n') || s.endsWith('\r'))
            s.chop(1);
        lines.push_back(s);
    }

    const AutoIndent::BlockEdit edit = AutoIndent::computeToggleComment(lines, *prof);
    if (!edit.changed)
        return;

    const int startPos = int(sci(SCI_POSITIONFROMLINE, lineFrom));
    const int endPos = int(sci(SCI_GETLINEENDPOSITION, lineTo));
    const QString joined = edit.newLines.join('\n');

    beginUndoAction();
    replaceRange(startPos, endPos, joined);
    if (hasSel) {
        const int newEndPos = startPos + int(joined.toUtf8().size());
        sci(SCI_SETSEL, startPos, newEndPos);
    } else {
        const int newEnd = int(sci(SCI_GETLINEENDPOSITION, lineFrom));
        sci(SCI_GOTOPOS, newEnd);
    }
    endUndoAction();
}

void LatexEditor::setEmptyHint(const QString &hint)
{
    if (!m_emptyHint) {
        m_emptyHint = new QLabel(viewport());
        m_emptyHint->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_emptyHint->setAlignment(Qt::AlignCenter);
        m_emptyHint->setTextFormat(Qt::RichText);
    }
    m_emptyHint->setText(hint);
    m_emptyHint->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                   .arg(ThemeManager::instance().palette().fgMuted.name()));
    updateEmptyHint();
}

void LatexEditor::updateEmptyHint()
{
    const bool show = !m_emptyHint->text().isEmpty() && length() == 0;
    if (show) {
        m_emptyHint->setGeometry(viewport()->rect());
        m_emptyHint->raise();
    }
    m_emptyHint->setVisible(show);
}

void LatexEditor::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    if (QsciLexer *lx = lexer()) {
        CodeLexer::applyTheme(lx, p, m_monoFont);
    }
    setFont(m_monoFont);
    setPaper(p.bg);
    setColor(p.fg);
    if (m_emptyHint)
        m_emptyHint->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(p.fgMuted.name()));
    setMarginsBackgroundColor(p.marginBg);
    setMarginsForegroundColor(p.marginFg);
    setMarginsFont(m_monoFont);
    setCaretForegroundColor(p.fg);
    setCaretLineBackgroundColor(p.caretLine);
    setSelectionBackgroundColor(p.selectionBg);
    setSelectionForegroundColor(p.selectionFg);
    setMatchedBraceBackgroundColor(p.surfaceBg);
    setMatchedBraceForegroundColor(p.accentText);
    setUnmatchedBraceBackgroundColor(p.diffDelBg);
    setUnmatchedBraceForegroundColor(p.errorFg);
    setFoldMarginColors(p.marginBg, p.marginBg);

    setIndicatorForegroundColor(p.errorFg, kErrorIndicator);
    setIndicatorForegroundColor(p.warningFg, kWarningIndicator);
    // Indicatori Trova: contrasto chiaro e scuro su tutte le occorrenze + occorrenza corrente
    const QColor findAllCol = p.isDark ? QColor("#e3b341") : QColor("#eab308");
    const QColor findCurCol = p.isDark ? QColor("#f97316") : QColor("#ea580c");
    setIndicatorForegroundColor(findAllCol, kFindAllIndicator);
    setIndicatorOutlineColor(findAllCol, kFindAllIndicator);
    sci(SCI_INDICSETALPHA, kFindAllIndicator, p.isDark ? 75 : 85);
    sci(SCI_INDICSETOUTLINEALPHA, kFindAllIndicator, p.isDark ? 160 : 185);
    setIndicatorForegroundColor(findCurCol, kFindCurrentIndicator);
    setIndicatorOutlineColor(findCurCol, kFindCurrentIndicator);
    sci(SCI_INDICSETALPHA, kFindCurrentIndicator, p.isDark ? 125 : 135);
    sci(SCI_INDICSETOUTLINEALPHA, kFindCurrentIndicator, 230);
    setMarkerBackgroundColor(p.errorFg, kErrorMarker);
    setMarkerForegroundColor(p.errorFg, kErrorMarker);
    setMarkerBackgroundColor(p.warningFg, kWarningMarker);
    setMarkerForegroundColor(p.warningFg, kWarningMarker);

    // Colora anche lo stile default di Scintilla per file senza lexer (Testo semplice)
    sci(SCI_STYLESETBACK, STYLE_DEFAULT, p.bg.red() | (p.bg.green() << 8) | (p.bg.blue() << 16));
    sci(SCI_STYLESETFORE, STYLE_DEFAULT, p.fg.red() | (p.fg.green() << 8) | (p.fg.blue() << 16));
    if (!lexer()) {
        sci(SCI_STYLECLEARALL);
    }
    sci(SCI_STYLESETBACK, STYLE_LINENUMBER, p.marginBg.red() | (p.marginBg.green() << 8) | (p.marginBg.blue() << 16));
    sci(SCI_STYLESETFORE, STYLE_LINENUMBER, p.marginFg.red() | (p.marginFg.green() << 8) | (p.marginFg.blue() << 16));

    if (m_popup)
        m_popup->applyTheme();
    viewport()->update();
}

QByteArray LatexEditor::utf8Text() const
{
    const long len = sci(SCI_GETTEXTLENGTH);
    QByteArray buf(len + 1, Qt::Uninitialized);
    SendScintilla(SCI_GETTEXT, (unsigned long)(len + 1), (void *)buf.data());
    buf.resize(len);
    return buf;
}

void LatexEditor::setUtf8Text(const QByteArray &utf8, bool markModified)
{
    if (utf8.contains('\0')) {
        setText(QString::fromUtf8(utf8));
        return;
    }
    const bool wasRo = isReadOnly();
    if (wasRo)
        sci(SCI_SETREADONLY, 0);
    // Su file grandi (> 64 KB) con a capo automatico attivo, disabilitare temporaneamente il wrap
    // durante SCI_SETTEXT evita che Scintilla misuri tutte le 20.000 righe sincronamente in un blocco
    // da ~460 ms: riattivandolo subito dopo, Scintilla avvolge in modo incrementale sui tick idle (~13 ms)!
    const long prevWrap = (m_wordWrapEnabled && utf8.size() > 65536) ? sci(SCI_GETWRAPMODE) : long(SC_WRAP_NONE);
    if (prevWrap != SC_WRAP_NONE)
        sci(SCI_SETWRAPMODE, SC_WRAP_NONE);
    if (!markModified) {
        sci(SCI_SETUNDOCOLLECTION, 0);
        SendScintilla(SCI_SETTEXT, static_cast<unsigned long>(0), utf8.constData());
        sci(SCI_EMPTYUNDOBUFFER);
        sci(SCI_SETUNDOCOLLECTION, 1);
        sci(SCI_SETSAVEPOINT);
    } else {
        // QsciScintilla::setModified(true) è no-op: lascia attiva la raccolta undo su SCI_SETTEXT
        // così Scintilla emette SCN_SAVEPOINTLEFT e isModified() resta true per le bozze recuperate.
        sci(SCI_SETUNDOCOLLECTION, 1);
        SendScintilla(SCI_SETTEXT, static_cast<unsigned long>(0), utf8.constData());
    }
    if (prevWrap != SC_WRAP_NONE)
        sci(SCI_SETWRAPMODE, prevWrap);
    if (wasRo)
        sci(SCI_SETREADONLY, 1);
}

int LatexEditor::cursorPosition() const
{
    return int(sci(SCI_GETCURRENTPOS));
}

void LatexEditor::currentLineColUtf8(int &line0, int &byteCol) const
{
    const int pos = cursorPosition();
    line0 = int(sci(SCI_LINEFROMPOSITION, pos));
    const int lineStart = int(sci(SCI_POSITIONFROMLINE, line0));
    byteCol = pos - lineStart;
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
    // Limita a 512 byte prima del cursore: evita copie O(100 KB) su righe minificate ad ogni tasto.
    int clampedStart = qMax(start, pos - kMaxLineBeforeCursorBytes);
    if (clampedStart > start) {
        // Allinea al confine UTF-8 successivo se abbiamo tagliato a metà di una sequenza multi-byte
        while (clampedStart < pos && (int(sci(SCI_GETCHARAT, clampedStart)) & 0xC0) == 0x80)
            ++clampedStart;
    }
    return range(clampedStart, pos);
}

QString LatexEditor::lineIndent() const
{
    const QString l = lineBeforeCursor();
    int i = 0;
    while (i < l.size() && (l.at(i) == ' ' || l.at(i) == '\t'))
        ++i;
    return l.left(i);
}

QString LatexEditor::wordPrefixBeforeCursor() const
{
    const QString before = lineBeforeCursor();
    int i = before.size();
    while (i > 0 && isIdentChar(before.at(i - 1)))
        --i;
    return before.mid(i);
}

QStringList LatexEditor::localDocumentWords(bool forceRefresh) const
{
    const int curPos = cursorPosition();
    const double now = Clock::nowMs();
    const bool movedFar = (m_docWordsCenterPos < 0) || (qAbs(curPos - m_docWordsCenterPos) > kDocWordsWindowRadiusBytes / 2);
    const bool staleTime = (now - m_docWordsAtMs) >= kDocWordsThrottleMs;
    if (m_docWordsRev != m_rev && (forceRefresh || movedFar || staleTime || m_docWords.isEmpty())) {
        const int docLen = int(sci(SCI_GETLENGTH));
        const int winStart = qMax(0, curPos - kDocWordsWindowRadiusBytes);
        const int winEnd = qMin(docLen, curPos + kDocWordsWindowRadiusBytes);
        const int winLen = winEnd - winStart;

        QByteArray buf;
        if (winLen > 0) {
            buf.resize(winLen + 1);
            SendScintilla(SCI_GETTEXTRANGE, long(winStart), long(winEnd), buf.data());
            buf.resize(winLen);
        }

        // Scanner diretto senza QRegularExpression su finestra ±32 KB attorno al cursore: < 0,2 ms!
        QSet<QByteArray> seen;
        seen.reserve(512);
        QStringList out;
        out.reserve(400);
        const char *p = buf.constData();
        int i = 0;
        while (i < winLen && out.size() < 400) {
            const unsigned char c = static_cast<unsigned char>(p[i]);
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_') {
                const int s = i++;
                while (i < winLen) {
                    const unsigned char ch = static_cast<unsigned char>(p[i]);
                    if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')
                        ++i;
                    else
                        break;
                }
                const int wlen = i - s;
                if (wlen >= 3 && wlen <= 64) {
                    const QByteArray tok(p + s, wlen);
                    if (!seen.contains(tok)) {
                        seen.insert(tok);
                        out << QString::fromLatin1(tok);
                    }
                }
            } else {
                ++i;
            }
        }
        auto *mut = const_cast<LatexEditor *>(this);
        mut->m_docWords = std::move(out);
        mut->m_docWordsRev = m_rev;
        mut->m_docWordsAtMs = now;
        mut->m_docWordsCenterPos = curPos;
    }
    return m_docWords;
}

void LatexEditor::resetLatencies()
{
    m_keyLatencies.clear();
    m_completionLatencies.clear();
}

void LatexEditor::triggerCompletion()
{
    updatePopup(true);
}

// ------------------------------------------------------------------ eventi

bool LatexEditor::event(QEvent *e)
{
    if (e->type() == QEvent::ShortcutOverride) {
        auto *ke = static_cast<QKeyEvent *>(e);
        const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
        const int key = ke->key();
        // Le scorciatoie di editing nativo (Annulla/Ripeti/Taglia/Copia/Incolla/Seleziona tutto)
        // vanno sempre direttamente all'editor quando ha il focus (nessun doppio undo né blocco).
        const bool isNativeEdit =
            (mods == Qt::ControlModifier &&
             (key == Qt::Key_Z || key == Qt::Key_Y || key == Qt::Key_X || key == Qt::Key_C ||
              key == Qt::Key_V || key == Qt::Key_A)) ||
            (mods == (Qt::ControlModifier | Qt::ShiftModifier) && key == Qt::Key_Z);
        if (isNativeEdit || isLatexShortcut(key, mods)) {
            e->accept();
            return true;
        }
    }
    return QsciScintilla::event(e);
}

void LatexEditor::keyPressEvent(QKeyEvent *e)
{
    // Il nome di un ambiente già chiuso si corregge in entrambi i capi, in un solo annullamento.
    const bool changes = m_isLatex && !isReadOnly() && !(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) &&
                         e->key() != Qt::Key_Shift;
    EnvironmentPair pair;
    if (changes) {
        const int a = int(sci(SCI_GETSELECTIONSTART)), b = int(sci(SCI_GETSELECTIONEND));
        pair = environmentAt(a);
        if (b > pair.start + pair.name.toUtf8().size())
            pair.partner = -1;
        // Appena inserito da un modello: i due nomi sono già campi collegati, ci pensa il modello.
        for (const Field &f : m_fields)
            if (f.number > 0 && f.start == pair.start)
                pair.partner = -1;
    }
    if (pair.partner < 0) {
        processKey(e);
        return;
    }
    const int length = int(sci(SCI_GETTEXTLENGTH));
    m_renamingEnvironment = true;
    beginUndoAction();
    processKey(e);
    syncEnvironment(pair, length);
    endUndoAction();
    m_renamingEnvironment = false;
}

void LatexEditor::processKey(QKeyEvent *e)
{
    if (handleLatexKey(e))
        return;
    const int key = e->key();
    const Qt::KeyboardModifiers mods = e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);

    // Ctrl+Spazio: attiva suggerimenti esplicitamente
    if (key == Qt::Key_Space && (e->modifiers() & Qt::ControlModifier)) {
        m_keyTime = Clock::nowMs();
        updatePopup(true);
        if (m_isLatex && !m_popup->isVisible() && m_ctx.kind == LatexContext::Kind::None && !isReadOnly())
            emit formulaPaletteRequested();
        return;
    }

    // Ctrl+/: commenta / scommenta riga o selezione
    if (key == Qt::Key_Slash && (e->modifiers() & Qt::ControlModifier) && !(e->modifiers() & Qt::AltModifier)) {
        m_keyTime = Clock::nowMs();
        hidePopup();
        toggleComment();
        return;
    }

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
                // Simbolo già scritto per intero dentro un campo: Tab passa al campo successivo.
                const int row = m_popup->currentRow();
                const CompletionEntry *en = row >= 0 && row < int(m_items.size()) ? m_items[row].entry : nullptr;
                if (!m_fields.empty() && en && m_ctx.kind == LatexContext::Kind::Command &&
                    en->trigger == m_ctx.prefix && en->snippet == m_ctx.prefix) {
                    hidePopup();
                    break;
                }
                acceptCompletion();
                return;
            }
            break;
        case Qt::Key_Escape:
            hidePopup();
            return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (!mods && (!m_isLatex || enterAcceptsCompletion())) {
                acceptCompletion();
                return;
            }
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
            updatePopup(false);
            return;
        }
    }

    const LanguageProfile *prof = LanguageRegistry::instance().findById(m_langId);

    // Helper per leggere una riga senza \r\n e convertire tra offset byte e QChar
    auto readLineClean = [this](int line0) -> QString {
        if (line0 < 0 || line0 >= lines())
            return {};
        const int s = int(sci(SCI_POSITIONFROMLINE, line0));
        const int epos = int(sci(SCI_GETLINEENDPOSITION, line0));
        return range(s, epos);
    };

    // Tab / Shift+Tab: indenta o de-indenta selezione (o unità del profilo per cursore singolo)
    if (!mods && (key == Qt::Key_Tab || key == Qt::Key_Backtab)) {
        const bool unindent = (key == Qt::Key_Backtab) || (e->modifiers() & Qt::ShiftModifier);
        const bool hasSel = hasSelectedText();
        int lineFrom = 0, idxFrom = 0, lineTo = 0, idxTo = 0;
        if (hasSel) {
            getSelection(&lineFrom, &idxFrom, &lineTo, &idxTo);
            if (lineTo > lineFrom && idxTo == 0)
                --lineTo;
        } else {
            getCursorPosition(&lineFrom, &idxFrom);
            lineTo = lineFrom;
        }

        if (hasSel || unindent) {
            QStringList block;
            for (int ln = lineFrom; ln <= lineTo; ++ln)
                block.push_back(readLineClean(ln));
            const AutoIndent::BlockEdit be = AutoIndent::computeIndentBlock(block, unindent, m_indentStyle);
            if (be.changed) {
                const int startPos = int(sci(SCI_POSITIONFROMLINE, lineFrom));
                const int endPos = int(sci(SCI_GETLINEENDPOSITION, lineTo));
                const QString joined = be.newLines.join('\n');
                beginUndoAction();
                replaceRange(startPos, endPos, joined);
                if (hasSel) {
                    sci(SCI_SETSEL, startPos, startPos + int(joined.toUtf8().size()));
                } else {
                    const int newLineStart = int(sci(SCI_POSITIONFROMLINE, lineFrom));
                    const int newEnd = int(sci(SCI_GETLINEENDPOSITION, lineFrom));
                    sci(SCI_GOTOPOS, qMin(newEnd, newLineStart + int(be.newLines.first().toUtf8().size())));
                }
                endUndoAction();
            }
            return;
        } else {
            // Cursore singolo + Tab: inserisce unità (tab per Go/Makefile, spazi per gli altri)
            const QString unit = AutoIndent::indentUnit(m_indentStyle);
            const int pos = cursorPosition();
            beginUndoAction();
            replaceRange(pos, pos, unit);
            sci(SCI_GOTOPOS, pos + int(unit.toUtf8().size()));
            endUndoAction();
            return;
        }
    }

    // Invio (Return / Enter): indentazione automatica guidata dal profilo + blocco su 3 righe
    if (!mods && (key == Qt::Key_Return || key == Qt::Key_Enter) && m_isLatex &&
        (closeEnvironmentOnEnter() || continueList()))
        return;

    if (!mods && (key == Qt::Key_Return || key == Qt::Key_Enter) && prof) {
        beginUndoAction();
        if (hasSelectedText())
            removeSelectedText();
        int pos = cursorPosition();
        const int line0 = int(sci(SCI_LINEFROMPOSITION, pos));
        const int lineStart = int(sci(SCI_POSITIONFROMLINE, line0));
        QString lineStr = readLineClean(line0);
        int charCol = range(lineStart, pos).size();

        // N11 (c4.sh): se la riga corrente è una parola chiave di rientro completa (es. "fi", "done", "end", "else"),
        // allineala al blocco di apertura prima di calcolare il ritorno a capo (tutto in 1 solo annullamento).
        if (!prof->indent.decreaseOnKeywords.isEmpty()) {
            const QString baseInd = AutoIndent::leadingWhitespace(lineStr);
            const QString rest = lineStr.mid(baseInd.size());
            int wEnd = 0;
            while (wEnd < rest.size() && (rest.at(wEnd).isLetterOrNumber() || rest.at(wEnd) == '_'))
                ++wEnd;
            if (wEnd > 0 && prof->indent.decreaseOnKeywords.contains(rest.left(wEnd))) {
                QStringList prevLines;
                const int prevStart = qMax(0, line0 - 200);
                prevLines.reserve(line0 - prevStart);
                for (int ln = prevStart; ln < line0; ++ln)
                    prevLines.push_back(readLineClean(ln));
                const AutoIndent::DedentEdit kd =
                    AutoIndent::computeNewlineKeywordDedent(lineStr, prevLines, *prof, m_indentStyle);
                if (kd.kind == AutoIndent::DedentEdit::ReplaceLinePrefix) {
                    const int oldPrefixBytes = lineStr.left(kd.replaceEndCol).toUtf8().size();
                    replaceRange(lineStart, lineStart + oldPrefixBytes, kd.replacement);
                    const int deltaBytes = kd.replacement.toUtf8().size() - oldPrefixBytes;
                    pos = qMax(lineStart, pos + deltaBytes);
                    lineStr = readLineClean(line0);
                    charCol = range(lineStart, pos).size();
                }
            }
        }

        const AutoIndent::NewlineEdit ne = AutoIndent::computeNewline(lineStr, charCol, *prof, m_indentStyle);
        const int rightConsumeBytes =
            ne.consumeRightChars > 0 ? lineStr.mid(charCol, ne.consumeRightChars).toUtf8().size() : 0;
        replaceRange(pos, pos + rightConsumeBytes, ne.insertText);
        const int newCursorPos = pos + int(ne.insertText.left(ne.cursorOffset).toUtf8().size());
        sci(SCI_GOTOPOS, newCursorPos);
        endUndoAction();
        hidePopup();
        return;
    }

    // Backspace fra coppia vuota auto-chiusa () [] {} "" '' ``
    if (!mods && key == Qt::Key_Backspace && !hasSelectedText() && m_autoCloseEnabled && prof) {
        const int pos = cursorPosition();
        const int line0 = int(sci(SCI_LINEFROMPOSITION, pos));
        const int lineStart = int(sci(SCI_POSITIONFROMLINE, line0));
        const QString lineStr = readLineClean(line0);
        const int charCol = range(lineStart, pos).size();
        if (AutoIndent::shouldBackspacePair(lineStr, charCol, *prof)) {
            const int prevBytes = lineStr.mid(charCol - 1, 1).toUtf8().size();
            const int nextBytes = lineStr.mid(charCol, 1).toUtf8().size();
            beginUndoAction();
            replaceRange(pos - prevBytes, pos + nextBytes, {});
            sci(SCI_GOTOPOS, pos - prevBytes);
            endUndoAction();
            updatePopup(false);
            return;
        }
    }

    // Carattere stampabile: 1) rientro elettrico, 2) chiusura automatica parentesi/virgolette
    if (printable && prof) {
        const QString typed = e->text();
        const bool hasSel = hasSelectedText();
        const int pos = cursorPosition();
        const int line0 = int(sci(SCI_LINEFROMPOSITION, pos));
        const int lineStart = int(sci(SCI_POSITIONFROMLINE, line0));
        const int lineEnd = int(sci(SCI_GETLINEENDPOSITION, line0));
        if (lineEnd - lineStart <= kMaxLineAutoIndentBytes) {
            const QString lineStr = range(lineStart, lineEnd);
            const int charCol = range(lineStart, pos).size();

        // 1) Rientro automatico (}, ), ], else/elif/except/fi/done/end, \end{}, </tag>)
        // Controlla prima con costo O(1) se il carattere può davvero attivare un rientro elettrico
        // prima di leggere le 200 righe precedenti da Scintilla!
        if (!hasSel && typed.size() == 1) {
            const QChar tc = typed.at(0);
            const bool isCloseCh = prof->indent.decreaseOnChars.contains(typed);
            const bool maybeLatexEnd = prof->indent.latexEnvs && tc == '}';
            const bool maybeHtmlEnd = prof->indent.htmlXmlTags && tc == '>';
            const bool maybeKwDelim =
                !prof->indent.decreaseOnKeywords.isEmpty() &&
                (tc == ' ' || tc == ':' || tc == ';' || tc == '(' || tc == ')' || tc == '#' || tc == '\t');
            if (isCloseCh || maybeLatexEnd || maybeHtmlEnd || maybeKwDelim) {
                const QString nextLineStr = (isCloseCh && line0 + 1 < lines()) ? readLineClean(line0 + 1) : QString();
                bool balancedAhead = false;
                if (m_autoCloseEnabled && isCloseCh && nextLineStr.trimmed() == typed) {
                    const QChar closeCh = tc;
                    const QChar openCh = (closeCh == '}') ? '{' : (closeCh == ']') ? '[' : '(';
                    int openCnt = 0, closeCnt = 0;
                    const int scanLines = qMin(lines(), 4000);
                    for (int ln = 0; ln < scanLines; ++ln) {
                        const QString clean = AutoIndent::stripStringsAndComments(readLineClean(ln), *prof);
                        for (QChar c : clean) {
                            if (c == openCh) ++openCnt;
                            else if (c == closeCh) ++closeCnt;
                        }
                    }
                    balancedAhead = (openCnt <= closeCnt);
                }

                // Legge le 200 righe precedenti solo quando serve davvero per trovare il blocco di apertura
                bool needPrevLines = false;
                if (maybeLatexEnd || maybeHtmlEnd) {
                    const QString trimmed = lineStr.left(charCol).trimmed();
                    needPrevLines = (maybeLatexEnd && trimmed.startsWith(QLatin1String("\\end{"))) ||
                                    (maybeHtmlEnd && trimmed.startsWith(QLatin1String("</")));
                } else if (maybeKwDelim) {
                    const QString baseInd = AutoIndent::leadingWhitespace(lineStr);
                    if (!baseInd.isEmpty() && charCol > baseInd.size()) {
                        const QString wordBefore = lineStr.mid(baseInd.size(), charCol - baseInd.size());
                        needPrevLines = prof->indent.decreaseOnKeywords.contains(wordBefore);
                    }
                }

                QStringList prevLines;
                if (needPrevLines) {
                    const int prevStart = qMax(0, line0 - 200);
                    prevLines.reserve(line0 - prevStart);
                    for (int ln = prevStart; ln < line0; ++ln)
                        prevLines.push_back(readLineClean(ln));
                }

                const AutoIndent::DedentEdit de = AutoIndent::computeElectricDedent(
                    lineStr, charCol, nextLineStr, typed, *prof, m_indentStyle, balancedAhead, prevLines);
                if (de.kind == AutoIndent::DedentEdit::SkipToNextLineEnd) {
                    const int nextLineStart = int(sci(SCI_POSITIONFROMLINE, line0 + 1));
                    const int nextLineEnd = int(sci(SCI_GETLINEENDPOSITION, line0 + 1));
                    beginUndoAction();
                    // Rimuove la riga vuota corrente (fino all'inizio della riga successiva) e posiziona il cursore dopo la parentesi
                    replaceRange(lineStart, nextLineStart, {});
                    const int removed = nextLineStart - lineStart;
                    sci(SCI_GOTOPOS, nextLineEnd - removed);
                    endUndoAction();
                    updatePopup(false);
                    return;
                }
                if (de.kind == AutoIndent::DedentEdit::ReplaceLinePrefix) {
                    const int fromByte = lineStart + int(lineStr.left(de.replaceStartCol).toUtf8().size());
                    const int toByte = lineStart + int(lineStr.left(de.replaceEndCol).toUtf8().size());
                    beginUndoAction();
                    replaceRange(fromByte, toByte, de.replacement);
                    sci(SCI_GOTOPOS, fromByte + int(de.replacement.toUtf8().size()));
                    endUndoAction();
                    updatePopup(false);
                    return;
                }
            }
        }

        // 2) Chiusura automatica parentesi e virgolette (disattivabile)
        if (m_autoCloseEnabled) {
            const QString selText = hasSel ? selectedText() : QString();
            const AutoIndent::AutoCloseEdit ac =
                AutoIndent::computeAutoClose(lineStr, charCol, typed, hasSel, selText, *prof);
            if (ac.kind == AutoIndent::AutoCloseEdit::WrapSelection) {
                const int selStart = int(sci(SCI_GETSELECTIONSTART));
                const int selEnd = int(sci(SCI_GETSELECTIONEND));
                beginUndoAction();
                replaceRange(selStart, selEnd, ac.insertText);
                const int innerStart = selStart + 1;
                const int innerEnd = selStart + int(ac.insertText.left(ac.cursorOffset).toUtf8().size());
                sci(SCI_SETSEL, innerStart, innerEnd);
                endUndoAction();
                return;
            }
            if (ac.kind == AutoIndent::AutoCloseEdit::SkipOver) {
                const int nextBytes = lineStr.mid(charCol, 1).toUtf8().size();
                sci(SCI_GOTOPOS, pos + nextBytes);
                updatePopup(false);
                return;
            }
            if (ac.kind == AutoIndent::AutoCloseEdit::InsertPair) {
                beginUndoAction();
                replaceRange(pos, pos, ac.insertText);
                sci(SCI_GOTOPOS, pos + int(ac.insertText.left(ac.cursorOffset).toUtf8().size()));
                endUndoAction();
                updatePopup(false);
                return;
            }
        }
        }
    }

    QsciScintilla::keyPressEvent(e);

    if (printable || key == Qt::Key_Backspace || key == Qt::Key_Delete) {
        updatePopup(false);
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
        if (m_keyLatencies.size() >= kMaxLatencySamples)
            m_keyLatencies.erase(m_keyLatencies.begin(), m_keyLatencies.begin() + kMaxLatencySamples / 2);
        m_keyLatencies.push_back(ms);
        TimingLog::instance().record("keystroke", {{"ms", ms}, {"tag", m_latencyTag}});
    }
}

SpellMarker *LatexEditor::spelling()
{
    if (!m_spelling)
        m_spelling = new SpellMarker(this);
    return m_spelling;
}

void LatexEditor::contextMenuEvent(QContextMenuEvent *e)
{
    int start = 0;
    const int pos = int(sci(SCI_POSITIONFROMPOINT, e->pos().x(), e->pos().y()));
    const QString word = m_spelling ? m_spelling->misspelledAt(pos, &start) : QString();
    if (word.isEmpty()) {
        QsciScintilla::contextMenuEvent(e);
        return;
    }
    // I suggerimenti arrivano dal thread del dizionario: il menu si apre subito e si completa.
    auto *menu = createStandardContextMenu();
    menu->setAttribute(Qt::WA_DeleteOnClose);
    QAction *top = menu->actions().value(0);
    auto *waiting = new QAction(tr("Cerco suggerimenti…"), menu);
    waiting->setEnabled(false);
    auto *add = new QAction(tr("Aggiungi «%1» al dizionario").arg(word), menu);
    connect(add, &QAction::triggered, this, [word] { SpellService::instance().addToUserDictionary(word); });
    menu->insertAction(top, waiting);
    menu->insertAction(top, add);
    menu->insertSeparator(top);
    SpellService::instance().suggest(m_spelling->language(), word,
        [this, self = QPointer<LatexEditor>(this), menu = QPointer<QMenu>(menu), waiting, start, word](const QStringList &list) {
            if (!self || !menu)
                return;
            for (const QString &s : list) {
                auto *a = new QAction(s, menu);
                connect(a, &QAction::triggered, this, [this, start, word, s] {
                    const int end = start + int(word.toUtf8().size());
                    if (range(start, end) != word)
                        return;
                    beginUndoAction();
                    replaceRange(start, end, s);
                    endUndoAction();
                });
                menu->insertAction(waiting, a);
            }
            waiting->setText(tr("Nessun suggerimento"));
            waiting->setVisible(list.isEmpty());
        });
    menu->popup(e->globalPos());
}

void LatexEditor::focusOutEvent(QFocusEvent *e)
{
    hidePopup();
    QsciScintilla::focusOutEvent(e);
}

void LatexEditor::mousePressEvent(QMouseEvent *e)
{
    hidePopup();
    if ((e->modifiers() & Qt::ControlModifier) && e->button() == Qt::LeftButton) {
        QsciScintilla::mousePressEvent(e);
        int line0 = 0, byteCol = 0;
        currentLineColUtf8(line0, byteCol);
        emit ctrlClicked(line0 + 1, byteCol);
        return;
    }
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
        m_fields.clear();
        return;
    }
    if (type & SC_MOD_INSERTTEXT) {
        const std::vector<int> order = navOrder();
        const int current = m_navIndex >= 0 && m_navIndex < int(order.size()) ? order[m_navIndex] : -1;
        for (Field &f : m_fields) {
            // I campi successivi (e l'uscita) restano dopo ciò che si scrive nel campo corrente che li tocca.
            const bool later = current > 0 && (f.number == 0 || f.number > current);
            if (pos < f.start || (later && pos == f.start)) {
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
    if (updated & (SC_UPDATE_V_SCROLL | SC_UPDATE_H_SCROLL)) {
        if (m_hasFindHighlights || m_langId == QLatin1String("markdown"))
            emit viewportChanged();
    }
    if (updated & (SC_UPDATE_SELECTION | SC_UPDATE_CONTENT))
        highlightEnvironment();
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

void LatexEditor::resizeEvent(QResizeEvent *e)
{
    QsciScintilla::resizeEvent(e);
    if (m_emptyHint && m_emptyHint->isVisible())
        m_emptyHint->setGeometry(viewport()->rect());
    if (m_hasFindHighlights)
        emit viewportChanged();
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
                return true;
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
    // Dentro il campo di un altro modello (es. \sqrt dentro \frac) i campi esterni restano attivi:
    // dopo quelli interni, Tab prosegue con i successivi.
    const int outerIdx = m_fields.empty() ? -1 : currentFieldIndex();
    const bool nested = outerIdx >= 0 && m_fields[outerIdx].number > 0 && from >= m_fields[outerIdx].start &&
                        to <= m_fields[outerIdx].end;
    const int outerNumber = nested ? m_fields[outerIdx].number : 0;
    if (!nested)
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
        fields.push_back({f.number, at, at + int(ex.text.mid(f.start, f.length).toUtf8().size())});
    }
    const bool onlyExit = std::all_of(fields.begin(), fields.end(), [](const Field &f) { return f.number == 0; });
    if (fields.empty() || onlyExit) {
        sci(SCI_GOTOPOS, fields.empty() ? from + total : fields.front().start);
        return;
    }
    if (!nested) {
        fields.push_back({-1, from, from + total});
        m_fields = fields;
        m_navIndex = 0;
        selectField(0);
        return;
    }

    // Rinumera: campo esterno corrente, campi interni, uscita interna, campi esterni successivi.
    std::set<int> inner;
    bool innerExit = false;
    for (const Field &f : fields) {
        if (f.number > 0)
            inner.insert(f.number);
        else
            innerExit = true;
    }
    const int added = int(inner.size()) + (innerExit ? 1 : 0);
    for (Field &f : m_fields)
        if (f.number > outerNumber)
            f.number += added;
    for (Field f : fields) {
        f.number = f.number > 0 ? outerNumber + 1 + int(std::distance(inner.begin(), inner.find(f.number)))
                                : outerNumber + added;
        m_fields.push_back(f);
    }
    selectField(m_navIndex + 1);
}

// La matematica non attraversa mai una riga vuota: partendo dal paragrafo, un punto di lettura
// casuale in mezzo a una formula non può invertire la risposta.
bool LatexEditor::isMathAt(int pos) const
{
    static const QRegularExpression blank(QStringLiteral("\n[ \t\r]*\n"));
    const QString before = range(qMax(0, pos - 8000), pos);
    const int cut = int(before.lastIndexOf(blank));
    if (cut < 0)
        return LatexContext::isMathMode(before);
    // Eccezione: un ambiente matematico ancora aperto. Lì una riga vuota è solo un punto da riempire.
    static const QRegularExpression edge(QStringLiteral(
        R"re((?<!\\)\\(?:(begin)|end)\{(?:equation|align|gather|multline|eqnarray|math|displaymath|flalign|alignat)\*?\}|(?<!\\)\\(?:(\[)|\]))re"));
    QRegularExpressionMatch last;
    for (auto it = edge.globalMatch(before); it.hasNext();)
        last = it.next();
    if (last.hasMatch() && last.capturedStart() < cut && (last.hasCaptured(1) || last.hasCaptured(2)))
        return LatexContext::isMathMode(before.mid(last.capturedStart()));
    return LatexContext::isMathMode(before.mid(cut));
}

void LatexEditor::insertEntry(int from, int to, const CompletionEntry &entry)
{
    if (!entry.mathOnly) {
        insertSnippet(from, to, entry.snippet);
        return;
    }
    if (isMathAt(from)) {
        insertSnippet(from, to, entry.formula ? entry.snippet + QStringLiteral("$0") : entry.snippet);
        return;
    }
    const int lineStart = int(sci(SCI_POSITIONFROMLINE, sci(SCI_LINEFROMPOSITION, from)));
    insertSnippet(from, to, wrapInMath(entry, range(lineStart, from).trimmed().isEmpty()));
}

void LatexEditor::insertFormula(const CompletionEntry &entry)
{
    if (isReadOnly() || !m_isLatex)
        return;
    hidePopup();
    insertEntry(int(sci(SCI_GETSELECTIONSTART)), int(sci(SCI_GETSELECTIONEND)), entry);
}

void LatexEditor::refreshDocumentMacros()
{
    // Solo il preambolo, e solo se è cambiato: nessun costo mentre si scrive nel corpo.
    QString head = range(0, qMin(int(sci(SCI_GETLENGTH)), 64 * 1024));
    const int body = int(head.indexOf(QLatin1String("\begin{document}")));
    if (body >= 0)
        head.truncate(body);
    if (head == m_docPreamble)
        return;
    m_items.clear(); // le voci mostrate puntano alle macro che stanno per cambiare
    m_docPreamble = head;
    m_docMacros = parseDocumentMacros(head);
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

int LatexEditor::completionCurrentRow() const
{
    return m_popup->currentRow();
}

void LatexEditor::hidePopup()
{
    m_popup->hide();
    m_items.clear();
    m_completionKeyTime = -1;
    m_popupCursorPos = -1;
}

void LatexEditor::refreshPopupGeometryAndShow(int prefixBytes)
{
    const int pos = cursorPosition();
    const int startPos = qMax(0, pos - prefixBytes);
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

void LatexEditor::updatePopup(bool explicitTrigger)
{
    if (sci(SCI_GETCURRENTPOS) != sci(SCI_GETANCHOR)) {
        hidePopup();
        return;
    }
    if (!m_isLatex) {
        updateCodePopup(explicitTrigger);
        return;
    }

    m_ctx = LatexContext::detect(lineBeforeCursor());
    if (m_ctx.kind == LatexContext::Kind::None) {
        hidePopup();
        return;
    }
    const int pos = cursorPosition();
    m_popupCursorPos = pos;
    if (m_ctx.kind == LatexContext::Kind::Command || m_ctx.kind == LatexContext::Kind::Environment)
        refreshDocumentMacros();
    std::vector<Item> items;
    QStringList labels;
    bool math = false;
    const auto &index = CompletionIndex::instance();
    switch (m_ctx.kind) {
    case LatexContext::Kind::Command: {
        math = isMathAt(pos);
        // Ordine: nome esatto, macro del documento, comandi LaTeX, formule pronte.
        const auto add = [&](const CompletionEntry *e) {
            for (const Item &it : items)
                if (it.entry->trigger == e->trigger)
                    return;
            items.push_back({m_ctx.kind, e, {}, {}, {}, false, false});
        };
        for (const CompletionEntry &e : m_docMacros.commands)
            if (e.trigger.startsWith(m_ctx.prefix))
                add(&e);
        for (const CompletionEntry *e : index.commands(m_ctx.prefix, math))
            add(e);
        for (const CompletionEntry *e : FormulaLibrary::instance().byPrefix(m_ctx.prefix))
            add(e);
        std::stable_partition(items.begin(), items.end(),
                              [this](const Item &it) { return it.entry->trigger == m_ctx.prefix; });
        if (items.size() == 1 && items[0].entry->trigger == m_ctx.prefix && items[0].entry->snippet == m_ctx.prefix)
            items.clear();
        break;
    }
    case LatexContext::Kind::Environment:
        for (const CompletionEntry &e : m_docMacros.environments)
            if (e.trigger.startsWith(m_ctx.prefix, Qt::CaseInsensitive))
                items.push_back({m_ctx.kind, &e, {}, {}, {}, false, false});
        for (const CompletionEntry *e : index.environments(m_ctx.prefix)) {
            const bool known = std::any_of(items.begin(), items.end(),
                                           [e](const Item &it) { return it.entry->trigger == e->trigger; });
            if (!known)
                items.push_back({m_ctx.kind, e, {}, {}, {}, false, false});
        }
        break;
    case LatexContext::Kind::Label:
        if (m_labelsRev != m_rev) {
            m_labels = LatexContext::labels(text());
            m_labelsRev = m_rev;
        }
        labels = m_labels;
        for (const QString &pl : m_projectLabels)
            if (!labels.contains(pl))
                labels << pl;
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
            items.push_back({m_ctx.kind, nullptr, v, {}, {}, false, false});
        if (items.size() > 60)
            items.resize(60);
        break;
    }
    case LatexContext::Kind::Path:
        items = pathItems();
        break;
    case LatexContext::Kind::None:
        break;
    }

    // Richiede anche completamento LSP asincrono (es. TexLab per etichette/citazioni/comandi)
    int line0 = 0, byteCol = 0;
    currentLineColUtf8(line0, byteCol);
    emit lspCompletionRequested(m_rev, pos, line0, byteCol);

    if (items.empty()) {
        hidePopup();
        return;
    }
    m_items = std::move(items);

    m_popup->setUpdatesEnabled(false);
    m_popup->clear();
    for (const Item &it : m_items) {
        QString label;
        if (it.entry && it.entry->formula) {
            label = it.entry->trigger + QStringLiteral("   ") + it.entry->detail + QStringLiteral("   ") +
                    prettyMath(it.entry->snippet).left(70);
        } else if (it.entry) {
            label = it.kind == LatexContext::Kind::Command ? snippetPreview(it.entry->snippet) : it.entry->trigger;
            label += QStringLiteral("   ") + it.entry->detail;
            if (!it.entry->package.isEmpty())
                label += QStringLiteral(" · richiede ") + it.entry->package;
            if (it.entry->mathOnly && !math && it.kind == LatexContext::Kind::Command)
                label += QStringLiteral(" · aggiunge $ $");
        } else {
            label = it.value;
            if (!it.detail.isEmpty())
                label += QStringLiteral("   ") + it.detail;
        }
        m_popup->addItem(label);
    }
    m_popup->setCurrentRow(0);
    m_popup->setUpdatesEnabled(true);
    refreshPopupGeometryAndShow(int(m_ctx.prefix.toUtf8().size()));
}

void LatexEditor::updateCodePopup(bool explicitTrigger)
{
    // In modalità testo semplice non apre automaticamente il popup di identificatori mentre si scrive
    // (resta disponibile con Ctrl+Spazio esplicito).
    if (!explicitTrigger && m_langId == QLatin1String("text")) {
        hidePopup();
        return;
    }

    m_codePrefix = wordPrefixBeforeCursor();
    const QString before = lineBeforeCursor();
    const bool memberTrigger = before.endsWith('.') || before.endsWith("::") || before.endsWith("->");
    if (!explicitTrigger && !memberTrigger && m_codePrefix.size() < 2) {
        hidePopup();
        return;
    }

    const int pos = cursorPosition();
    m_popupCursorPos = pos;

    // Richiede completamenti LSP asincroni subito
    int line0 = 0, byteCol = 0;
    currentLineColUtf8(line0, byteCol);
    emit lspCompletionRequested(m_rev, pos, line0, byteCol);

    // Primo elenco immediato da parole chiave + tipi + parole locali del documento
    std::vector<Item> items;
    QSet<QString> seen;
    auto consider = [&](const QString &w, const QString &detail) {
        if (w.isEmpty() || w == m_codePrefix || seen.contains(w))
            return;
        if (!m_codePrefix.isEmpty() && !w.startsWith(m_codePrefix, Qt::CaseInsensitive))
            return;
        seen.insert(w);
        items.push_back({LatexContext::Kind::None, nullptr, w, w, detail, true, false});
    };

    if (!memberTrigger) {
        if (const LanguageProfile *prof = LanguageRegistry::instance().findById(m_langId)) {
            for (const QString &k : prof->keywords)
                consider(k, tr("parola chiave"));
            for (const QString &t : prof->types)
                consider(t, tr("tipo"));
        }
        for (const QString &w : localDocumentWords(explicitTrigger))
            consider(w, tr("locale"));
    }

    if (items.size() > 50)
        items.resize(50);

    if (items.empty()) {
        // Mantiene aperto solo se arriveranno risposte LSP su trigger esplicito/membro
        if (!explicitTrigger && !memberTrigger)
            hidePopup();
        else
            m_items.clear();
        return;
    }

    m_items = std::move(items);
    m_popup->setUpdatesEnabled(false);
    m_popup->clear();
    for (const Item &it : m_items) {
        QString label = it.value;
        if (!it.detail.isEmpty())
            label += QStringLiteral("   ") + it.detail;
        m_popup->addItem(label);
    }
    m_popup->setCurrentRow(0);
    m_popup->setUpdatesEnabled(true);
    refreshPopupGeometryAndShow(int(m_codePrefix.toUtf8().size()));
}

void LatexEditor::mergeLspCompletions(quint64 rev, int expectedCursorPos, const QVector<LspCompletionItem> &lspItems)
{
    // Regola §6 / §7: le risposte tardive vengono ignorate se il cursore ha cambiato contesto o testo.
    if (rev != m_rev || cursorPosition() != expectedCursorPos || lspItems.isEmpty())
        return;

    const QString prefix = m_isLatex ? m_ctx.prefix : m_codePrefix;
    const int selectedRow = m_popup->isVisible() ? m_popup->currentRow() : 0;

    QSet<QString> existing;
    for (const Item &it : m_items)
        existing.insert(it.entry ? it.entry->trigger : it.value);

    int added = 0;
    for (const LspCompletionItem &li : lspItems) {
        QString key = li.label;
        if (key.isEmpty())
            continue;
        if (!prefix.isEmpty() && !key.startsWith(prefix, Qt::CaseInsensitive) &&
            !(m_isLatex && prefix.startsWith('\\') && ('\\' + key).startsWith(prefix, Qt::CaseInsensitive)))
            continue;
        if (existing.contains(key))
            continue;
        existing.insert(key);
        Item it;
        it.isCode = !m_isLatex;
        it.kind = m_isLatex ? m_ctx.kind : LatexContext::Kind::None;
        it.value = key;
        it.insertText = li.insertText.isEmpty() ? key : li.insertText;
        it.detail = li.detail.isEmpty() ? tr("LSP") : li.detail;
        it.fromLsp = true;
        m_items.push_back(it);
        QString rowText = it.value;
        if (!it.detail.isEmpty())
            rowText += QStringLiteral("   ") + it.detail;
        m_popup->addItem(rowText);
        if (++added >= 40)
            break;
    }

    if (added == 0)
        return;

    // Non spostare mai la selezione corrente se il popup era già visibile!
    if (m_popup->isVisible()) {
        if (selectedRow >= 0 && selectedRow < m_popup->count())
            m_popup->setCurrentRow(selectedRow);
    } else {
        m_popup->setCurrentRow(0);
        refreshPopupGeometryAndShow(int(prefix.toUtf8().size()));
    }
}

// In LaTeX Invio va a capo, tranne quando si sceglie un ambiente: lì un a capo spezzerebbe il \begin.
bool LatexEditor::enterAcceptsCompletion() const
{
    if (m_ctx.kind == LatexContext::Kind::Environment)
        return true;
    const int row = m_popup->currentRow();
    const CompletionEntry *en = row >= 0 && row < int(m_items.size()) ? m_items[row].entry : nullptr;
    return m_ctx.kind == LatexContext::Kind::Command && en && en->trigger == QLatin1String("\\begin") &&
           m_ctx.prefix.size() >= 4;
}

// Quanti \begin{env} del documento non hanno il loro \end{env} (negativo se ci sono \end in più).
int LatexEditor::unclosedEnvironments(const QString &env) const
{
    const QByteArray all = LatexContext::withoutComments(text()).toUtf8(), name = env.toUtf8();
    return int(all.count("\\begin{" + name + "}")) - int(all.count("\\end{" + name + "}"));
}

// Invio dopo un \begin{...} scritto a mano: aggiunge il corpo e il \end, se manca.
bool LatexEditor::closeEnvironmentOnEnter()
{
    static const QRegularExpression re(QStringLiteral(
        R"re(^\s*\\begin\{([A-Za-z]+\*?)\}(?:\[[^\]]*\]|\{(?:[^{}]|\{[^{}]*\})*\})*\s*$)re"));
    const int pos = cursorPosition();
    const int line = int(sci(SCI_LINEFROMPOSITION, pos));
    if (!m_autoCloseEnabled || isReadOnly() || hasSelectedText() || pos != int(sci(SCI_GETLINEENDPOSITION, line)))
        return false;
    const auto m = re.match(range(int(sci(SCI_POSITIONFROMLINE, line)), pos));
    if (!m.hasMatch() || unclosedEnvironments(m.captured(1)) <= 0)
        return false;
    const QString env = m.captured(1);
    insertSnippet(pos, pos, "\n\t" + CompletionIndex::instance().environmentBody(env) + "\n\\end{" + env + "}");
    return true;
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
    const QString codePrefix = m_codePrefix;
    hidePopup();
    const int pos = cursorPosition();

    if (item.isCode) {
        const int from = pos - int(codePrefix.toUtf8().size());
        const QString textToInsert = item.insertText.isEmpty() ? item.value : item.insertText;
        m_internalEdit = true;
        beginUndoAction();
        replaceRange(from, pos, textToInsert);
        endUndoAction();
        m_internalEdit = false;
        sci(SCI_GOTOPOS, from + int(textToInsert.toUtf8().size()));
        return;
    }

    const int from = pos - int(ctx.prefix.toUtf8().size());

    switch (item.kind) {
    case LatexContext::Kind::Command: {
        if (item.entry) {
            insertEntry(from, pos, *item.entry);
            updatePopup(false);
        } else {
            const QString ins = item.insertText.isEmpty() ? item.value : item.insertText;
            insertSnippet(from, pos, ins);
        }
        break;
    }
    case LatexContext::Kind::Environment: {
        const QString env = item.entry ? item.entry->trigger : item.value;
        const QString body = CompletionIndex::instance().environmentBody(env);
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
        const bool alone = after.trimmed().isEmpty() || after.trimmed() == QLatin1String("}");
        // La riga che si sta scrivendo può contare già come apertura, se la graffa è stata chiusa da sola.
        const int own = after.startsWith('}') && ctx.prefix == env ? 1 : 0;
        if (isBegin && alone && !m_renamingEnvironment && unclosedEnvironments(env) - own >= 0) {
            insertSnippet(from, lineEnd, env + "}\n\t" + body + "\n\\end{" + env + "}");
        } else {
            const bool closing = after.startsWith('}');
            insertSnippet(from, pos + (closing ? 1 : 0), env + "}$0");
        }
        break;
    }
    case LatexContext::Kind::Label:
    case LatexContext::Kind::Path:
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

// ------------------------------------------------------------------ errori e diagnostica

void LatexEditor::showError(int line, const QString &message)
{
    EditorDiagnostic d;
    d.line = line;
    d.isWarning = false;
    d.message = message;
    setDiagnostics({d});
}

void LatexEditor::setDiagnostics(const QVector<EditorDiagnostic> &diags)
{
    clearErrors();
    m_diagnostics = diags;
    const int totalLines = lines();
    for (const EditorDiagnostic &d : diags) {
        if (d.line <= 0 || d.line > totalLines)
            continue;
        const int l = d.line - 1;
        const int lineStart = int(sci(SCI_POSITIONFROMLINE, l));
        const int lineEnd = int(sci(SCI_GETLINEENDPOSITION, l));
        const int start = qBound(lineStart, lineStart + d.colStart, lineEnd);
        const int end = (d.colEnd > d.colStart) ? qBound(start + 1, lineStart + d.colEnd, lineEnd)
                                                : qMax(start + 1, lineEnd);
        sci(SCI_SETINDICATORCURRENT, d.isWarning ? kWarningIndicator : kErrorIndicator);
        sci(SCI_INDICATORFILLRANGE, start, qMax(1, end - start));
        markerAdd(l, d.isWarning ? kWarningMarker : kErrorMarker);
    }
}

void LatexEditor::clearErrors()
{
    m_diagnostics.clear();
    const long len = sci(SCI_GETLENGTH);
    sci(SCI_SETINDICATORCURRENT, kErrorIndicator);
    sci(SCI_INDICATORCLEARRANGE, 0, len);
    sci(SCI_SETINDICATORCURRENT, kWarningIndicator);
    sci(SCI_INDICATORCLEARRANGE, 0, len);
    markerDeleteAll(kErrorMarker);
    markerDeleteAll(kWarningMarker);
}

void LatexEditor::goToLine(int line, int col, bool takeFocus)
{
    if (line <= 0)
        return;
    const int l = qBound(0, line - 1, qMax(0, lines() - 1));
    setCursorPosition(l, qMax(0, col));
    sci(SCI_ENSUREVISIBLEENFORCEPOLICY, l);
    sci(SCI_VERTICALCENTRECARET);
    ensureLineVisible(l);
    if (takeFocus)
        setFocus();
}

int LatexEditor::firstVisibleDocLine() const
{
    const int firstVis = int(sci(SCI_GETFIRSTVISIBLELINE));
    return qBound(0, int(sci(SCI_DOCLINEFROMVISIBLE, firstVis)), qMax(0, lines() - 1));
}

bool LatexEditor::isScrolledToBottom() const
{
    const int lineCount = lines();
    if (lineCount <= 1)
        return true;
    if (const QScrollBar *sb = verticalScrollBar(); sb && sb->maximum() > 0 && sb->value() >= sb->maximum() - 1)
        return true;
    const int firstVis = int(sci(SCI_GETFIRSTVISIBLELINE));
    const int onScreen = qMax(1, int(sci(SCI_LINESONSCREEN)));
    const int lastVis = int(sci(SCI_VISIBLEFROMDOCLINE, lineCount - 1)) +
                        qMax(1, int(sci(SCI_WRAPCOUNT, lineCount - 1)));
    return firstVis + onScreen >= lastVis;
}

void LatexEditor::scrollToDocLine(int line0)
{
    const int l = qBound(0, line0, qMax(0, lines() - 1));
    const int vis = int(sci(SCI_VISIBLEFROMDOCLINE, l));
    sci(SCI_SETFIRSTVISIBLELINE, vis);
    if (m_hasFindHighlights || m_langId == QLatin1String("markdown"))
        emit viewportChanged();
}

QPair<int, int> LatexEditor::visibleByteRange(int marginLines) const
{
    const int docLen = int(sci(SCI_GETLENGTH));
    if (docLen <= 0)
        return {0, 0};
    const int firstVis = int(sci(SCI_GETFIRSTVISIBLELINE));
    const int onScreen = qMax(1, int(sci(SCI_LINESONSCREEN)));
    const int totalLines = qMax(1, lines());
    const int startLine = qMax(0, int(sci(SCI_DOCLINEFROMVISIBLE, firstVis)) - marginLines);
    const int endVis = firstVis + onScreen + marginLines;
    const int endLine = qBound(startLine, int(sci(SCI_DOCLINEFROMVISIBLE, endVis)), totalLines - 1);
    const int startByte = int(sci(SCI_POSITIONFROMLINE, startLine));
    const int endByte = int(sci(SCI_GETLINEENDPOSITION, endLine));
    return {qBound(0, startByte, docLen), qBound(startByte, endByte, docLen)};
}

void LatexEditor::setFindHighlights(const QVector<QPair<int, int>> &ranges, int currentStart, int currentLen)
{
    const int docLen = int(sci(SCI_GETLENGTH));
    // Pulisce in modo mirato solo la finestra precedente (evita scansione di 10 MB su Scintilla)
    if (m_findClearTo > m_findClearFrom) {
        const int a = qBound(0, m_findClearFrom, docLen);
        const int b = qBound(a, m_findClearTo, docLen);
        if (b > a) {
            sci(SCI_SETINDICATORCURRENT, kFindAllIndicator);
            sci(SCI_INDICATORCLEARRANGE, a, b - a);
            sci(SCI_SETINDICATORCURRENT, kFindCurrentIndicator);
            sci(SCI_INDICATORCLEARRANGE, a, b - a);
        }
    }

    int minPos = docLen;
    int maxPos = 0;
    int applied = 0;
    sci(SCI_SETINDICATORCURRENT, kFindAllIndicator);
    for (const auto &r : ranges) {
        if (r.second <= 0 || r.first < 0 || r.first >= docLen)
            continue;
        const int len = qMin(r.second, docLen - r.first);
        sci(SCI_INDICATORFILLRANGE, r.first, len);
        minPos = qMin(minPos, r.first);
        maxPos = qMax(maxPos, r.first + len);
        ++applied;
    }

    if (currentStart >= 0 && currentLen > 0 && currentStart < docLen) {
        const int len = qMin(currentLen, docLen - currentStart);
        sci(SCI_SETINDICATORCURRENT, kFindCurrentIndicator);
        sci(SCI_INDICATORFILLRANGE, currentStart, len);
        minPos = qMin(minPos, currentStart);
        maxPos = qMax(maxPos, currentStart + len);
    }

    m_hasFindHighlights = (applied > 0 || (currentStart >= 0 && currentLen > 0));
    m_visibleFindHighlightCount = applied;
    if (maxPos > minPos) {
        m_findClearFrom = minPos;
        m_findClearTo = maxPos;
    } else {
        m_findClearFrom = 0;
        m_findClearTo = 0;
    }
}

void LatexEditor::clearFindHighlights()
{
    const int docLen = int(sci(SCI_GETLENGTH));
    if (m_hasFindHighlights && docLen > 0) {
        sci(SCI_SETINDICATORCURRENT, kFindAllIndicator);
        sci(SCI_INDICATORCLEARRANGE, 0, docLen);
        sci(SCI_SETINDICATORCURRENT, kFindCurrentIndicator);
        sci(SCI_INDICATORCLEARRANGE, 0, docLen);
    }
    m_hasFindHighlights = false;
    m_findClearFrom = 0;
    m_findClearTo = 0;
    m_visibleFindHighlightCount = 0;
}

void LatexEditor::selectByteRange(int start, int length)
{
    const int docLen = int(sci(SCI_GETLENGTH));
    const int a = qBound(0, start, docLen);
    const int b = qBound(a, start + qMax(0, length), docLen);
    const int line = int(sci(SCI_LINEFROMPOSITION, a));
    sci(SCI_ENSUREVISIBLEENFORCEPOLICY, line);
    sci(SCI_SETSEL, a, b);
    sci(SCI_SCROLLCARET);
}

QPair<int, int> LatexEditor::selectionByteRange() const
{
    const int s = int(sci(SCI_GETSELECTIONSTART));
    const int e = int(sci(SCI_GETSELECTIONEND));
    return {qMin(s, e), qMax(s, e)};
}

void LatexEditor::replaceByteRange(int start, int length, const QByteArray &utf8)
{
    if (isReadOnly())
        return;
    const int docLen = int(sci(SCI_GETLENGTH));
    const int a = qBound(0, start, docLen);
    const int b = qBound(a, start + qMax(0, length), docLen);
    beginUndoAction();
    sci(SCI_SETTARGETSTART, a);
    sci(SCI_SETTARGETEND, b);
    SendScintilla(SCI_REPLACETARGET, static_cast<unsigned long>(utf8.size()), utf8.constData());
    sci(SCI_SETSEL, a, a + int(utf8.size()));
    endUndoAction();
}

bool LatexEditor::replaceByteSpanAtomic(int startByte, int endByte, const QByteArray &utf8)
{
    if (isReadOnly())
        return false;
    const int docLen = int(sci(SCI_GETLENGTH));
    if (startByte < 0 || endByte < startByte || endByte > docLen)
        return false;
    beginUndoAction();
    sci(SCI_SETTARGETSTART, startByte);
    sci(SCI_SETTARGETEND, endByte);
    SendScintilla(SCI_REPLACETARGET, static_cast<unsigned long>(utf8.size()), utf8.constData());
    endUndoAction();
    return true;
}

int LatexEditor::replaceAllByteRanges(const QVector<QPair<int, int>> &ranges, const QVector<QByteArray> &replacements)
{
    if (isReadOnly() || ranges.isEmpty() || ranges.size() != replacements.size())
        return 0;
    const int docLen = int(sci(SCI_GETLENGTH));
    // Ordina in ordine decrescente per sostituire dal fondo senza spostare gli offset precedenti
    QVector<int> order(ranges.size());
    for (int i = 0; i < ranges.size(); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(),
              [&ranges](int lhs, int rhs) { return ranges[lhs].first > ranges[rhs].first; });

    int count = 0;
    beginUndoAction();
    int lastStart = docLen + 1;
    for (int idx : order) {
        const int a = ranges[idx].first;
        const int len = ranges[idx].second;
        if (a < 0 || len < 0 || a + len > docLen || a + len > lastStart)
            continue;
        const QByteArray &rep = replacements[idx];
        sci(SCI_SETTARGETSTART, a);
        sci(SCI_SETTARGETEND, a + len);
        SendScintilla(SCI_REPLACETARGET, static_cast<unsigned long>(rep.size()), rep.constData());
        lastStart = a;
        ++count;
    }
    endUndoAction();
    return count;
}
