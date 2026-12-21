#include "TerminalWidget.h"

#include "Clock.h"
#include "ThemeManager.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QMetaObject>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cstring>

namespace {
// Limiti generosi ma sicuri: seq 1 9000 (~44 KB) viene elaborato integralmente in ~3 ms,
// mentre un flood infinito da centinaia di MB/s viene drenato a fette <= 6 ms senza mai bloccare la UI.
constexpr int kMaxPendingBytes = 2 * 1024 * 1024;
constexpr int kSubFlushBytes = 32 * 1024;
constexpr int kMaxFlushBytesPerTick = 128 * 1024;
constexpr double kFlushTickBudgetMs = 6.0;

QString cellToQString(const VTermScreenCell &cell)
{
    if (cell.chars[0] == 0)
        return QStringLiteral(" ");
    QString out;
    for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i] != 0; ++i) {
        const char32_t cp = cell.chars[i];
        out += QString::fromUcs4(&cp, 1);
    }
    return out;
}

QString rowCellsToTrimmedString(const QVector<VTermScreenCell> &cells)
{
    QString s;
    s.reserve(cells.size());
    for (int c = 0; c < cells.size();) {
        const VTermScreenCell &cell = cells.at(c);
        s += cellToQString(cell);
        c += qMax(1, int(cell.width));
    }
    while (s.endsWith(' '))
        s.chop(1);
    return s;
}
} // namespace

// ------------------------------------------------------------------ GridView (libvterm + QPainter)

class TerminalWidget::GridView : public QAbstractScrollArea {
public:
    explicit GridView(TerminalWidget *owner, QWidget *parent = nullptr)
        : QAbstractScrollArea(parent), m_owner(owner)
    {
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_InputMethodEnabled, true);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        viewport()->setCursor(Qt::IBeamCursor);
        viewport()->setAutoFillBackground(false);

        m_font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        m_font.setPointSize(10);
        m_font.setStyleHint(QFont::Monospace);
        updateMetrics();

        initVterm(24, 80);
        applyTheme();
    }

    ~GridView() override
    {
        if (m_vt) {
            vterm_free(m_vt);
            m_vt = nullptr;
        }
    }

    void initVterm(int rows, int cols)
    {
        if (m_vt)
            vterm_free(m_vt);
        m_rows = qMax(4, rows);
        m_cols = qMax(20, cols);
        m_vt = vterm_new(m_rows, m_cols);
        vterm_set_utf8(m_vt, 1);

        vterm_output_set_callback(m_vt, &GridView::cbOutput, this);

        m_state = vterm_obtain_state(m_vt);
        m_screen = vterm_obtain_screen(m_vt);
        vterm_screen_enable_altscreen(m_screen, 1);
        vterm_screen_enable_reflow(m_screen, true);

        static const VTermScreenCallbacks cbs = {
            &GridView::cbDamage,
            &GridView::cbMoverect,
            &GridView::cbMovecursor,
            &GridView::cbSettermprop,
            &GridView::cbBell,
            &GridView::cbResize,
            &GridView::cbSbPushline,
            &GridView::cbSbPopline,
            &GridView::cbSbClear,
        };
        vterm_screen_set_callbacks(m_screen, &cbs, this);
        vterm_screen_reset(m_screen, 1);
        applyTheme();
        updateScrollbar(true);
    }

    void resetAll()
    {
        m_scrollback.clear();
        m_sbDropped = 0;
        m_altScreen = false;
        m_hasSelection = false;
        m_cursorPos = {0, 0};
        m_cursorVisible = true;
        if (m_screen)
            vterm_screen_reset(m_screen, 1);
        applyTheme();
        updateScrollbar(true);
        viewport()->update();
    }

    void feedBytes(const QByteArray &bytes)
    {
        feedBytesRaw(bytes.constData(), bytes.size());
    }

    void feedBytesRaw(const char *data, int len)
    {
        if (!m_vt || !data || len <= 0)
            return;
        const bool wasAtBottom = (verticalScrollBar()->value() >= verticalScrollBar()->maximum() - 1);
        vterm_input_write(m_vt, data, size_t(len));
        vterm_screen_flush_damage(m_screen);
        updateScrollbar(wasAtBottom);
        viewport()->update();
    }

    void applyTheme()
    {
        if (!m_vt || !m_state || !m_screen)
            return;
        const ThemePalette &p = ThemeManager::instance().palette();
        VTermColor fg, bg;
        vterm_color_rgb(&fg, uint8_t(p.termFg.red()), uint8_t(p.termFg.green()), uint8_t(p.termFg.blue()));
        vterm_color_rgb(&bg, uint8_t(p.termBg.red()), uint8_t(p.termBg.green()), uint8_t(p.termBg.blue()));
        vterm_state_set_default_colors(m_state, &fg, &bg);
        vterm_screen_set_default_colors(m_screen, &fg, &bg);
        for (int i = 0; i < 16; ++i) {
            const QColor &c = p.termAnsi[size_t(i)];
            VTermColor vc;
            vterm_color_rgb(&vc, uint8_t(c.red()), uint8_t(c.green()), uint8_t(c.blue()));
            vterm_state_set_palette_color(m_state, i, &vc);
        }
        viewport()->update();
    }

    QColor resolveColor(VTermColor col, bool isFg) const
    {
        const ThemePalette &p = ThemeManager::instance().palette();
        if (VTERM_COLOR_IS_DEFAULT_FG(&col))
            return p.termFg;
        if (VTERM_COLOR_IS_DEFAULT_BG(&col))
            return p.termBg;
        if (VTERM_COLOR_IS_INDEXED(&col)) {
            if (col.indexed.idx < 16)
                return p.termAnsi[col.indexed.idx];
            vterm_screen_convert_color_to_rgb(m_screen, &col);
        }
        if (VTERM_COLOR_IS_RGB(&col))
            return QColor(col.rgb.red, col.rgb.green, col.rgb.blue);
        return isFg ? p.termFg : p.termBg;
    }

    QColor cellForeground(int screenRow, int screenCol) const
    {
        if (!m_screen || screenRow < 0 || screenRow >= m_rows || screenCol < 0 || screenCol >= m_cols)
            return ThemeManager::instance().palette().termFg;
        VTermScreenCell cell{};
        vterm_screen_get_cell(m_screen, {screenRow, screenCol}, &cell);
        return resolveColor(cell.attrs.reverse ? cell.bg : cell.fg, !cell.attrs.reverse);
    }

    QString activeScreenText() const
    {
        if (!m_screen)
            return {};
        QStringList lines;
        lines.reserve(m_rows);
        for (int r = 0; r < m_rows; ++r)
            lines << screenRowText(r);
        while (!lines.isEmpty() && lines.last().isEmpty())
            lines.removeLast();
        return lines.join('\n');
    }

    QString fullPlainText() const
    {
        if (!m_screen)
            return {};
        if (m_altScreen)
            return activeScreenText();
        QStringList lines;
        lines.reserve(int(m_scrollback.size()) + m_rows);
        for (const auto &row : m_scrollback)
            lines << rowCellsToTrimmedString(row);
        for (int r = 0; r < m_rows; ++r)
            lines << screenRowText(r);
        while (!lines.isEmpty() && lines.last().isEmpty())
            lines.removeLast();
        return lines.join('\n');
    }

    int totalLineCount() const
    {
        return m_altScreen ? m_rows : (int(m_scrollback.size()) + m_rows);
    }

    int rows() const { return m_rows; }
    int cols() const { return m_cols; }
    bool isAltScreen() const { return m_altScreen; }
    qint64 scrollbackDropped() const { return m_sbDropped; }

    void copySelection() const
    {
        if (!m_hasSelection)
            return;
        auto [a, b] = orderedSelection();
        QStringList out;
        for (int row = a.first; row <= b.first; ++row) {
            QString line = virtualRowText(row);
            const int cStart = (row == a.first) ? a.second : 0;
            const int cEnd = (row == b.first) ? b.second : line.size();
            if (cStart < line.size())
                out << line.mid(cStart, qMax(0, cEnd - cStart));
            else
                out << QString();
        }
        QApplication::clipboard()->setText(out.join('\n'));
    }

    void pasteText(const QString &text)
    {
        if (!m_vt || text.isEmpty() || !m_owner->m_pty.isRunning())
            return;
        // Usa le API di libvterm per supportare bracketed paste (?2004h/l) automaticamente!
        vterm_keyboard_start_paste(m_vt);
        QString norm = text;
        norm.replace(QStringLiteral("\r\n"), QStringLiteral("\r"));
        norm.replace(QChar('\n'), QChar('\r'));
        m_owner->m_pty.writeInput(norm.toUtf8());
        vterm_keyboard_end_paste(m_vt);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const ThemePalette &pal = ThemeManager::instance().palette();
        QPainter p(viewport());
        p.fillRect(viewport()->rect(), pal.termBg);
        if (!m_screen)
            return;

        const int sbSize = m_altScreen ? 0 : int(m_scrollback.size());
        const int topRow = m_altScreen ? 0 : verticalScrollBar()->value();
        const int visibleRows = qMax(1, viewport()->height() / m_cellH + 1);

        QFont fonts[4] = {m_font, m_font, m_font, m_font};
        fonts[1].setBold(true);
        fonts[2].setItalic(true);
        fonts[3].setBold(true);
        fonts[3].setItalic(true);
        int activeFontStyle = -1;

        auto sel = orderedSelection();
        QString runText;
        runText.reserve(m_cols);

        for (int vr = 0; vr < visibleRows; ++vr) {
            const int absRow = topRow + vr;
            if (absRow >= sbSize + m_rows)
                break;
            const int y = vr * m_cellH;
            const bool fromSb = (absRow < sbSize);
            const QVector<VTermScreenCell> *sbRow = fromSb ? &m_scrollback[size_t(absRow)] : nullptr;
            const int sbCols = sbRow ? int(sbRow->size()) : m_cols;
            const bool cursorOnRow = m_cursorVisible && (absRow == sbSize + m_cursorPos.row);
            const bool selOnRow = m_hasSelection && absRow >= sel.first.first && absRow <= sel.second.first;
            const int colLimit = (fromSb && !cursorOnRow && !selOnRow) ? qMin(m_cols, sbCols) : m_cols;

            auto readCell = [&](int col, VTermScreenCell &out) {
                if (fromSb) {
                    if (col < sbCols) {
                        out = sbRow->at(col);
                    } else {
                        out = {};
                        out.width = 1;
                        out.fg.type = VTERM_COLOR_DEFAULT_FG;
                        out.bg.type = VTERM_COLOR_DEFAULT_BG;
                    }
                } else {
                    vterm_screen_get_cell(m_screen, {absRow - sbSize, col}, &out);
                }
            };

            for (int c = 0; c < colLimit;) {
                VTermScreenCell cell{};
                readCell(c, cell);

                const int cw = qMax(1, int(cell.width));
                QColor fg = resolveColor(cell.fg, true);
                QColor bg = resolveColor(cell.bg, false);
                if (cell.attrs.reverse)
                    std::swap(fg, bg);

                const bool selected = selOnRow && isCellSelected(absRow, c, sel.first, sel.second);
                if (selected) {
                    bg = pal.selectionBg;
                    fg = pal.selectionFg;
                }
                const bool isCursor = cursorOnRow && (c == m_cursorPos.col);

                // Percorso veloce: accorpa sequenze contigue di celle semplici con stesso stile/colore in una sola drawText
                const bool batchable = !isCursor && cw == 1 && !cell.attrs.conceal &&
                                       cell.attrs.underline == VTERM_UNDERLINE_OFF && !cell.attrs.strike &&
                                       cell.chars[0] != 0 && cell.chars[1] == 0 && cell.chars[0] < 0x10000;
                if (batchable) {
                    const int styleIdx = (cell.attrs.bold ? 1 : 0) | (cell.attrs.italic ? 2 : 0);
                    runText.clear();
                    runText.append(QChar(char16_t(cell.chars[0])));
                    const int runStart = c;
                    ++c;
                    while (c < colLimit) {
                        if (cursorOnRow && c == m_cursorPos.col)
                            break;
                        VTermScreenCell nxt{};
                        readCell(c, nxt);
                        if (nxt.width > 1 || nxt.attrs.conceal || nxt.attrs.underline != VTERM_UNDERLINE_OFF ||
                            nxt.attrs.strike || nxt.chars[0] == 0 || nxt.chars[1] != 0 || nxt.chars[0] >= 0x10000)
                            break;
                        const int nxtStyle = (nxt.attrs.bold ? 1 : 0) | (nxt.attrs.italic ? 2 : 0);
                        if (nxtStyle != styleIdx)
                            break;
                        QColor nfg = resolveColor(nxt.fg, true);
                        QColor nbg = resolveColor(nxt.bg, false);
                        if (nxt.attrs.reverse)
                            std::swap(nfg, nbg);
                        const bool nsel = selOnRow && isCellSelected(absRow, c, sel.first, sel.second);
                        if (nsel) {
                            nbg = pal.selectionBg;
                            nfg = pal.selectionFg;
                        }
                        if (nfg != fg || nbg != bg)
                            break;
                        runText.append(QChar(char16_t(nxt.chars[0])));
                        ++c;
                    }
                    const int runX = 4 + runStart * m_cellW;
                    const int runW = (c - runStart) * m_cellW;
                    if (bg != pal.termBg)
                        p.fillRect(QRect(runX, y, runW, m_cellH), bg);
                    if (activeFontStyle != styleIdx) {
                        p.setFont(fonts[styleIdx]);
                        activeFontStyle = styleIdx;
                    }
                    p.setPen(fg);
                    p.drawText(runX, y + m_ascent, runText);
                    continue;
                }

                const int x = 4 + c * m_cellW;
                const QRect cellRect(x, y, cw * m_cellW, m_cellH);
                if (bg != pal.termBg || selected)
                    p.fillRect(cellRect, bg);

                if (isCursor) {
                    if (hasFocus()) {
                        p.fillRect(cellRect, pal.termFg);
                        fg = pal.termBg;
                    } else {
                        p.setPen(pal.termFg);
                        p.drawRect(cellRect.adjusted(0, 0, -1, -1));
                    }
                }

                if (cell.chars[0] != 0 && !cell.attrs.conceal) {
                    const int styleIdx = (cell.attrs.bold ? 1 : 0) | (cell.attrs.italic ? 2 : 0);
                    if (activeFontStyle != styleIdx) {
                        p.setFont(fonts[styleIdx]);
                        activeFontStyle = styleIdx;
                    }
                    p.setPen(fg);
                    p.drawText(x, y + m_ascent, cellToQString(cell));
                }

                if (cell.attrs.underline != VTERM_UNDERLINE_OFF) {
                    p.setPen(fg);
                    p.drawLine(x, y + m_cellH - 2, x + cw * m_cellW - 1, y + m_cellH - 2);
                }
                if (cell.attrs.strike) {
                    p.setPen(fg);
                    p.drawLine(x, y + m_cellH / 2, x + cw * m_cellW - 1, y + m_cellH / 2);
                }

                c += cw;
            }
        }
    }

    void resizeEvent(QResizeEvent *e) override
    {
        QAbstractScrollArea::resizeEvent(e);
        const int newCols = qBound(20, (viewport()->width() - 8) / qMax(1, m_cellW), 400);
        const int newRows = qBound(4, viewport()->height() / qMax(1, m_cellH), 160);
        if (m_vt && (newRows != m_rows || newCols != m_cols)) {
            m_rows = newRows;
            m_cols = newCols;
            vterm_set_size(m_vt, m_rows, m_cols);
            vterm_screen_flush_damage(m_screen);
            m_owner->m_pty.resize(m_cols, m_rows);
            updateScrollbar(true);
            viewport()->update();
        }
    }

    void scrollContentsBy(int, int) override
    {
        viewport()->update();
    }

    void wheelEvent(QWheelEvent *e) override
    {
        const int delta = e->angleDelta().y();
        if (delta != 0) {
            const int step = (delta > 0 ? -3 : 3);
            verticalScrollBar()->setValue(verticalScrollBar()->value() + step);
            e->accept();
            return;
        }
        QAbstractScrollArea::wheelEvent(e);
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton) {
            setFocus();
            const auto pos = pixelToCell(e->position().toPoint());
            m_selecting = true;
            m_selStart = pos;
            m_selEnd = pos;
            m_hasSelection = false;
            viewport()->update();
        } else if (e->button() == Qt::MiddleButton) {
            pasteText(QApplication::clipboard()->text(QClipboard::Selection));
        }
        QAbstractScrollArea::mousePressEvent(e);
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (m_selecting && (e->buttons() & Qt::LeftButton)) {
            m_selEnd = pixelToCell(e->position().toPoint());
            m_hasSelection = (m_selEnd != m_selStart);
            viewport()->update();
        }
        QAbstractScrollArea::mouseMoveEvent(e);
    }

    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && m_selecting) {
            m_selecting = false;
            if (!m_hasSelection) {
                const auto pos = pixelToCell(e->position().toPoint());
                const QString lineText = virtualRowText(pos.first);
                QString file;
                int line = 0, col = 0;
                if (TerminalWidget::parseErrorLocation(lineText, m_owner->m_baseDir, file, line, col) &&
                    QFileInfo::exists(file)) {
                    emit m_owner->errorLocationClicked(file, line, col);
                }
            }
        }
        QAbstractScrollArea::mouseReleaseEvent(e);
    }

    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::ShortcutOverride) {
            auto *ke = static_cast<QKeyEvent *>(e);
            const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
            const int key = ke->key();
            // Non lasciare che le scorciatoie del menu Modifica / File rubino tasti al terminale:
            // Ctrl+C (SIGINT), Ctrl+Z (SIGTSTP), Ctrl+F, Ctrl+G, Ctrl+H, Ctrl+A, Ctrl+X, Ctrl+V,
            // Ctrl+Y, Ctrl+D, Ctrl+R, Ctrl+U, Ctrl+W, Ctrl+K, Ctrl+E, F3/Shift+F3 restano nel terminale.
            // Restano invece globali i comandi IDE di navigazione/pannelli: Ctrl+J, Ctrl+B, Ctrl+L,
            // Ctrl+P, Ctrl+Q, F5, Shift+F5, Ctrl+Shift+F, Ctrl+Shift+G.
            if (mods == Qt::ControlModifier) {
                switch (key) {
                case Qt::Key_C:
                case Qt::Key_Z:
                case Qt::Key_Y:
                case Qt::Key_X:
                case Qt::Key_V:
                case Qt::Key_A:
                case Qt::Key_F:
                case Qt::Key_G:
                case Qt::Key_H:
                case Qt::Key_D:
                case Qt::Key_R:
                case Qt::Key_U:
                case Qt::Key_W:
                case Qt::Key_K:
                case Qt::Key_E:
                    e->accept();
                    return true;
                default:
                    break;
                }
            }
            if ((mods == (Qt::ControlModifier | Qt::ShiftModifier) &&
                 (key == Qt::Key_C || key == Qt::Key_V || key == Qt::Key_Z)) ||
                ((mods == Qt::NoModifier || mods == Qt::ShiftModifier) && key == Qt::Key_F3) ||
                (mods == Qt::NoModifier && key == Qt::Key_Escape)) {
                e->accept();
                return true;
            }
        }
        return QAbstractScrollArea::event(e);
    }

    void keyPressEvent(QKeyEvent *e) override
    {
        const auto mods = e->modifiers();

        // Copia / Incolla (Ctrl+Shift+C / Ctrl+Shift+V)
        if ((mods & Qt::ControlModifier) && (mods & Qt::ShiftModifier)) {
            if (e->key() == Qt::Key_C) {
                copySelection();
                return;
            }
            if (e->key() == Qt::Key_V) {
                pasteText(QApplication::clipboard()->text());
                return;
            }
        }

        // Scrollback da tastiera (Shift+PageUp / Shift+PageDown)
        if ((mods & Qt::ShiftModifier) && !m_altScreen) {
            if (e->key() == Qt::Key_PageUp) {
                verticalScrollBar()->setValue(verticalScrollBar()->value() - qMax(1, m_rows - 1));
                return;
            }
            if (e->key() == Qt::Key_PageDown) {
                verticalScrollBar()->setValue(verticalScrollBar()->value() + qMax(1, m_rows - 1));
                return;
            }
        }

        if (!m_owner->m_pty.isRunning() || !m_vt)
            return;

        // Qualsiasi input riporta la vista in fondo allo scrollback
        if (!m_altScreen)
            verticalScrollBar()->setValue(verticalScrollBar()->maximum());

        VTermModifier vmod = VTERM_MOD_NONE;
        if (mods & Qt::ShiftModifier)
            vmod = VTermModifier(vmod | VTERM_MOD_SHIFT);
        if (mods & Qt::AltModifier)
            vmod = VTermModifier(vmod | VTERM_MOD_ALT);
        if (mods & Qt::ControlModifier)
            vmod = VTermModifier(vmod | VTERM_MOD_CTRL);

        if (mods == Qt::ControlModifier && e->key() == Qt::Key_C && m_hasSelection) {
            copySelection();
            return;
        }

        VTermKey vkey = VTERM_KEY_NONE;
        switch (e->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter: vkey = VTERM_KEY_ENTER; break;
        case Qt::Key_Tab: vkey = VTERM_KEY_TAB; break;
        case Qt::Key_Backspace: vkey = VTERM_KEY_BACKSPACE; break;
        case Qt::Key_Escape: vkey = VTERM_KEY_ESCAPE; break;
        case Qt::Key_Up: vkey = VTERM_KEY_UP; break;
        case Qt::Key_Down: vkey = VTERM_KEY_DOWN; break;
        case Qt::Key_Left: vkey = VTERM_KEY_LEFT; break;
        case Qt::Key_Right: vkey = VTERM_KEY_RIGHT; break;
        case Qt::Key_Insert: vkey = VTERM_KEY_INS; break;
        case Qt::Key_Delete: vkey = VTERM_KEY_DEL; break;
        case Qt::Key_Home: vkey = VTERM_KEY_HOME; break;
        case Qt::Key_End: vkey = VTERM_KEY_END; break;
        case Qt::Key_PageUp: vkey = VTERM_KEY_PAGEUP; break;
        case Qt::Key_PageDown: vkey = VTERM_KEY_PAGEDOWN; break;
        default:
            if (e->key() >= Qt::Key_F1 && e->key() <= Qt::Key_F12)
                vkey = VTermKey(VTERM_KEY_FUNCTION_0 + (e->key() - Qt::Key_F1 + 1));
            break;
        }

        if (vkey != VTERM_KEY_NONE) {
            vterm_keyboard_key(m_vt, vkey, vmod);
            return;
        }

        if ((mods & Qt::ControlModifier) && e->key() >= Qt::Key_A && e->key() <= Qt::Key_Z) {
            vterm_keyboard_unichar(m_vt, uint32_t('a' + (e->key() - Qt::Key_A)), vmod);
            return;
        }

        const QString txt = e->text();
        if (!txt.isEmpty()) {
            const auto ucs4 = txt.toUcs4();
            for (char32_t cp : ucs4)
                vterm_keyboard_unichar(m_vt, uint32_t(cp), (mods & Qt::AltModifier) ? VTERM_MOD_ALT : VTERM_MOD_NONE);
        }
    }

    bool focusNextPrevChild(bool) override
    {
        return false; // Tab appartiene al terminale
    }

private:
    void updateMetrics()
    {
        const QFontMetrics fm(m_font);
        m_cellW = qMax(6, fm.horizontalAdvance('M'));
        m_cellH = qMax(12, fm.height());
        m_ascent = fm.ascent();
    }

    QString screenRowText(int r) const
    {
        QVector<VTermScreenCell> row;
        row.resize(m_cols);
        for (int c = 0; c < m_cols; ++c)
            vterm_screen_get_cell(m_screen, {r, c}, &row[c]);
        return rowCellsToTrimmedString(row);
    }

    QString virtualRowText(int absRow) const
    {
        const int sbSize = m_altScreen ? 0 : int(m_scrollback.size());
        if (absRow < 0 || absRow >= sbSize + m_rows)
            return {};
        if (absRow < sbSize)
            return rowCellsToTrimmedString(m_scrollback[size_t(absRow)]);
        return screenRowText(absRow - sbSize);
    }

    QPair<int, int> pixelToCell(const QPoint &pt) const
    {
        const int topRow = m_altScreen ? 0 : verticalScrollBar()->value();
        const int row = qMax(0, topRow + pt.y() / qMax(1, m_cellH));
        const int col = qBound(0, (pt.x() - 4) / qMax(1, m_cellW), m_cols);
        return {row, col};
    }

    QPair<QPair<int, int>, QPair<int, int>> orderedSelection() const
    {
        if (m_selStart <= m_selEnd)
            return {m_selStart, m_selEnd};
        return {m_selEnd, m_selStart};
    }

    static bool isCellSelected(int r, int c, const QPair<int, int> &a, const QPair<int, int> &b)
    {
        if (r < a.first || r > b.first)
            return false;
        if (r == a.first && c < a.second)
            return false;
        if (r == b.first && c > b.second)
            return false;
        return true;
    }

    void updateScrollbar(bool stickToBottom)
    {
        const int maxVal = m_altScreen ? 0 : int(m_scrollback.size());
        verticalScrollBar()->setPageStep(m_rows);
        verticalScrollBar()->setSingleStep(1);
        verticalScrollBar()->setRange(0, maxVal);
        if (stickToBottom)
            verticalScrollBar()->setValue(maxVal);
    }

    // ---- Callback libvterm ----
    static void cbOutput(const char *s, size_t len, void *user)
    {
        auto *self = static_cast<GridView *>(user);
        if (self->m_owner && len > 0)
            self->m_owner->m_pty.writeInput(QByteArray(s, int(len)));
    }

    static int cbDamage(VTermRect, void *) { return 1; }
    static int cbMoverect(VTermRect, VTermRect, void *) { return 1; }

    static int cbMovecursor(VTermPos pos, VTermPos, int visible, void *user)
    {
        auto *self = static_cast<GridView *>(user);
        self->m_cursorPos = pos;
        self->m_cursorVisible = (visible != 0);
        return 1;
    }

    static int cbSettermprop(VTermProp prop, VTermValue *val, void *user)
    {
        auto *self = static_cast<GridView *>(user);
        if (prop == VTERM_PROP_ALTSCREEN) {
            self->m_altScreen = (val->boolean != 0);
            self->m_hasSelection = false;
            self->updateScrollbar(true);
        } else if (prop == VTERM_PROP_CURSORVISIBLE) {
            self->m_cursorVisible = (val->boolean != 0);
        }
        return 1;
    }

    static int cbBell(void *) { return 1; }

    static int cbResize(int rows, int cols, void *user)
    {
        auto *self = static_cast<GridView *>(user);
        self->m_rows = rows;
        self->m_cols = cols;
        return 1;
    }

    static int cbSbPushline(int cols, const VTermScreenCell *cells, void *user)
    {
        auto *self = static_cast<GridView *>(user);
        // Rimuove le celle finali vuote con sfondo/attributi predefiniti: riduce di 5–8x la RAM dello scrollback.
        int trimmedCols = cols;
        while (trimmedCols > 0) {
            const VTermScreenCell &c = cells[trimmedCols - 1];
            if (c.chars[0] == 0 && c.width <= 1 && VTERM_COLOR_IS_DEFAULT_BG(&c.bg) &&
                !c.attrs.reverse && c.attrs.underline == VTERM_UNDERLINE_OFF && !c.attrs.strike) {
                --trimmedCols;
            } else {
                break;
            }
        }
        QVector<VTermScreenCell> row(trimmedCols);
        if (trimmedCols > 0)
            std::memcpy(row.data(), cells, size_t(trimmedCols) * sizeof(VTermScreenCell));
        const int maxSb = qMax(100, TerminalWidget::kMaxScrollbackLines - self->m_rows);
        while (int(self->m_scrollback.size()) >= maxSb) {
            self->m_scrollback.pop_front();
            ++self->m_sbDropped;
        }
        self->m_scrollback.push_back(std::move(row));
        return 1;
    }

    static int cbSbPopline(int cols, VTermScreenCell *cells, void *user)
    {
        auto *self = static_cast<GridView *>(user);
        if (self->m_scrollback.empty())
            return 0;
        const QVector<VTermScreenCell> &last = self->m_scrollback.back();
        const int copyN = qMin(cols, int(last.size()));
        std::memcpy(cells, last.constData(), size_t(copyN) * sizeof(VTermScreenCell));
        for (int c = copyN; c < cols; ++c) {
            std::memset(&cells[c], 0, sizeof(VTermScreenCell));
            cells[c].width = 1;
            cells[c].fg.type = VTERM_COLOR_DEFAULT_FG;
            cells[c].bg.type = VTERM_COLOR_DEFAULT_BG;
        }
        self->m_scrollback.pop_back();
        return 1;
    }

    static int cbSbClear(void *user)
    {
        auto *self = static_cast<GridView *>(user);
        self->m_scrollback.clear();
        return 1;
    }

    TerminalWidget *m_owner = nullptr;
    VTerm *m_vt = nullptr;
    VTermState *m_state = nullptr;
    VTermScreen *m_screen = nullptr;
    int m_rows = 24;
    int m_cols = 80;
    VTermPos m_cursorPos{0, 0};
    bool m_cursorVisible = true;
    bool m_altScreen = false;

    std::deque<QVector<VTermScreenCell>> m_scrollback;
    qint64 m_sbDropped = 0;

    QFont m_font;
    int m_cellW = 8;
    int m_cellH = 16;
    int m_ascent = 12;

    bool m_selecting = false;
    bool m_hasSelection = false;
    QPair<int, int> m_selStart{0, 0};
    QPair<int, int> m_selEnd{0, 0};
};

// ------------------------------------------------------------------ TerminalWidget

TerminalWidget::TerminalWidget(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_droppedBanner = new QLabel;
    m_droppedBanner->setContentsMargins(8, 2, 8, 2);
    m_droppedBanner->hide();
    layout->addWidget(m_droppedBanner);

    m_grid = new GridView(this);
    layout->addWidget(m_grid, 1);

    m_flushTimer.setSingleShot(true);
    m_flushTimer.setInterval(16);
    connect(&m_flushTimer, &QTimer::timeout, this, &TerminalWidget::flushPendingOutput);

    connect(&m_pty, &PtyProcess::outputReady, this, &TerminalWidget::onPtyOutput);
    connect(&m_pty, &PtyProcess::finished, this, [this](int code, bool crashed) {
        m_pendingFinish = true;
        m_pendingExitCode = code;
        m_pendingCrashed = crashed;
        // Drena a fette temporali <= 6 ms senza bloccare mai il thread grafico; emette processFinished al termine.
        flushPendingOutput();
    });
    connect(&m_pty, &PtyProcess::startFailed, this, [this](const QString &err) {
        appendSystemMessage(err, true);
        emit processFinished(127, false);
    });

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &TerminalWidget::applyTheme);
    applyTheme();
}

TerminalWidget::~TerminalWidget()
{
    m_flushTimer.stop();
    m_pty.stopProcessTree();
}

void TerminalWidget::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_droppedBanner->setStyleSheet(QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3; font-size: 11px;")
                                       .arg(p.infoBannerBg.name(), p.infoBannerFg.name(), p.infoBannerBorder.name()));
    if (m_grid)
        m_grid->applyTheme();
}

bool TerminalWidget::startProcess(const QString &program, const QStringList &args, const QString &workingDir,
                                  const QStringList &extraEnv)
{
    if (!workingDir.isEmpty())
        m_baseDir = workingDir;
    m_flushTimer.stop();
    m_pendingRaw.clear();
    m_pendingOffset = 0;
    m_utf8Tail.clear();
    m_pendingFinish = false;
    return m_pty.start(program, args, workingDir, extraEnv, m_grid->cols(), m_grid->rows());
}

void TerminalWidget::stopProcess()
{
    m_flushTimer.stop();
    m_pendingRaw.clear();
    m_pendingOffset = 0;
    if (m_pendingRaw.capacity() > 512 * 1024)
        m_pendingRaw.squeeze();
    m_utf8Tail.clear();
    m_pendingFinish = false;
    m_pty.stopProcessTree();
}

void TerminalWidget::sendText(const QString &text)
{
    m_pty.writeInput(text.toUtf8());
}

void TerminalWidget::sendRaw(const QByteArray &data)
{
    m_pty.writeInput(data);
}

void TerminalWidget::clearOutput()
{
    // «Pulisci» scarta l'output in coda, ma non la fine del processo: se era in attesa del drenaggio,
    // processFinished va comunque emesso, altrimenti RunController resta occupato e compila → esegui si ferma.
    const bool finishPending = m_pendingFinish;
    const int finishCode = m_pendingExitCode;
    const bool finishCrashed = m_pendingCrashed;
    m_flushTimer.stop();
    m_pendingRaw.clear();
    m_pendingOffset = 0;
    if (m_pendingRaw.capacity() > 512 * 1024)
        m_pendingRaw.squeeze();
    m_utf8Tail.clear();
    m_pendingFinish = false;
    m_floodDroppedLines = 0;
    m_grid->resetAll();
    m_droppedBanner->hide();
    if (finishPending) {
        QMetaObject::invokeMethod(
            this, [this, finishCode, finishCrashed] { emit processFinished(finishCode, finishCrashed); },
            Qt::QueuedConnection);
    }
}

void TerminalWidget::focusTerminal()
{
    m_grid->setFocus();
}

QString TerminalWidget::plainText() const { return m_grid->fullPlainText(); }
QString TerminalWidget::activeScreenText() const { return m_grid->activeScreenText(); }
bool TerminalWidget::isAltScreen() const { return m_grid->isAltScreen(); }
qint64 TerminalWidget::droppedLines() const { return m_grid->scrollbackDropped() + m_floodDroppedLines; }
int TerminalWidget::visibleLineCount() const { return m_grid->totalLineCount(); }
int TerminalWidget::terminalRows() const { return m_grid->rows(); }
int TerminalWidget::terminalCols() const { return m_grid->cols(); }

QColor TerminalWidget::cellForegroundColor(int screenRow, int screenCol) const
{
    return m_grid->cellForeground(screenRow, screenCol);
}

void TerminalWidget::appendSystemMessage(const QString &text, bool isError)
{
    // Usa codice ANSI SGR pulito (rosso 31 per errore, grigio 90 per info) così segue il tema
    const QByteArray prefix = isError ? "\r\n\x1b[1;31m" : "\r\n\x1b[90m";
    QByteArray msg = text.toUtf8();
    msg.replace("\n", "\r\n");
    m_grid->feedBytes(prefix + msg + "\x1b[0m\r\n");
    updateDroppedBanner();
}

void TerminalWidget::compactPendingIfNeeded()
{
    if (m_pendingOffset >= m_pendingRaw.size()) {
        m_pendingRaw.clear();
        m_pendingOffset = 0;
        if (m_pendingRaw.capacity() > 512 * 1024)
            m_pendingRaw.squeeze();
    } else if (m_pendingOffset >= 256 * 1024 && m_pendingOffset * 2 >= m_pendingRaw.size()) {
        m_pendingRaw.remove(0, m_pendingOffset);
        m_pendingOffset = 0;
    }
}

void TerminalWidget::onPtyOutput(const QByteArray &data)
{
    m_pendingRaw.append(data);
    const int avail = pendingByteCount();
    if (avail > kMaxPendingBytes) {
        const int excess = avail - kMaxPendingBytes;
        const int cut = m_pendingRaw.indexOf('\n', m_pendingOffset + excess);
        const int newOffset = (cut >= 0) ? (cut + 1) : (m_pendingOffset + excess);
        const char *p = m_pendingRaw.constData();
        qint64 nlCount = 0;
        for (int i = m_pendingOffset; i < newOffset; ++i)
            if (p[i] == '\n')
                ++nlCount;
        m_floodDroppedLines += nlCount + 1;
        m_pendingOffset = newOffset;
        compactPendingIfNeeded();
    }
    if (!m_flushTimer.isActive())
        m_flushTimer.start(16);
}

static int incompleteUtf8TailLength(const char *data, int n)
{
    if (n <= 0)
        return 0;
    // Cerca all'indietro fino a 3 byte un lead byte UTF-8 la cui sequenza non è ancora completa
    for (int back = 1; back <= qMin(3, n); ++back) {
        const unsigned char b = static_cast<unsigned char>(data[n - back]);
        if ((b & 0x80) == 0)
            return 0; // ASCII completo
        if ((b & 0xC0) == 0x80)
            continue; // byte di continuazione: continua a cercare il lead byte
        int expectedLen = 0;
        if ((b & 0xE0) == 0xC0)
            expectedLen = 2;
        else if ((b & 0xF0) == 0xE0)
            expectedLen = 3;
        else if ((b & 0xF8) == 0xF0)
            expectedLen = 4;
        else
            return 0; // byte non valido
        return (back < expectedLen) ? back : 0;
    }
    return 0;
}

void TerminalWidget::flushPendingOutput()
{
    const double tickStart = Clock::nowMs();
    int processed = 0;
    bool fedAny = false;

    while (pendingByteCount() > 0 && processed < kMaxFlushBytesPerTick) {
        const int take = qMin(pendingByteCount(), qMin(kSubFlushBytes, kMaxFlushBytesPerTick - processed));
        if (m_utf8Tail.isEmpty()) {
            const char *ptr = m_pendingRaw.constData() + m_pendingOffset;
            const int tail = incompleteUtf8TailLength(ptr, take);
            const int emitLen = take - tail;
            if (emitLen > 0) {
                m_grid->feedBytesRaw(ptr, emitLen);
                fedAny = true;
            }
            if (tail > 0)
                m_utf8Tail = QByteArray(ptr + emitLen, tail);
        } else {
            QByteArray chunk = m_utf8Tail;
            chunk.append(m_pendingRaw.constData() + m_pendingOffset, take);
            m_utf8Tail.clear();
            const int tail = incompleteUtf8TailLength(chunk.constData(), chunk.size());
            if (tail > 0) {
                m_utf8Tail = chunk.right(tail);
                chunk.chop(tail);
            }
            if (!chunk.isEmpty()) {
                m_grid->feedBytes(chunk);
                fedAny = true;
            }
        }
        m_pendingOffset += take;
        processed += take;
        if (Clock::nowMs() - tickStart >= kFlushTickBudgetMs)
            break;
    }

    compactPendingIfNeeded();
    if (fedAny)
        updateDroppedBanner();

    if (pendingByteCount() > 0) {
        // Durante lo svuotamento finale dopo exit usa 0 ms per terminare subito senza blocchi UI;
        // durante lo streaming continuo usa 16 ms per coalescing fluido a 60 fps.
        m_flushTimer.start(m_pendingFinish ? 0 : 16);
        return;
    }

    if (m_pendingFinish) {
        if (!m_utf8Tail.isEmpty()) {
            m_grid->feedBytes(m_utf8Tail);
            m_utf8Tail.clear();
            updateDroppedBanner();
        }
        const int code = m_pendingExitCode;
        const bool crashed = m_pendingCrashed;
        m_pendingFinish = false;
        emit processFinished(code, crashed);
    }
}

void TerminalWidget::updateDroppedBanner()
{
    const qint64 dropped = droppedLines();
    if (dropped > 0) {
        m_droppedBanner->setText(
            dropped == 1
                ? tr("Output troncato: 1 riga precedente scartata (limite storico %1 righe).").arg(kMaxScrollbackLines)
                : tr("Output troncato: %1 righe precedenti scartate (limite storico %2 righe).")
                      .arg(dropped)
                      .arg(kMaxScrollbackLines));
        m_droppedBanner->show();
    } else {
        m_droppedBanner->hide();
    }
}

bool TerminalWidget::parseErrorLocation(const QString &line, const QString &baseDir,
                                        QString &outFile, int &outLine, int &outCol)
{
    // 1) Python traceback: File "/path/to/foo.py", line 12
    static const QRegularExpression pyRe(QStringLiteral("File \"([^\"]+)\", line (\\d+)"));
    if (auto m = pyRe.match(line); m.hasMatch()) {
        outFile = m.captured(1);
        outLine = m.captured(2).toInt();
        outCol = 0;
        if (!QFileInfo(outFile).isAbsolute() && !baseDir.isEmpty())
            outFile = QDir(baseDir).filePath(outFile);
        return outLine > 0;
    }

    // 2) GCC / Clang / Rust / Go / generico: path/file.ext:line[:col]
    static const QRegularExpression stdRe(
        QStringLiteral("(?:-->\\s*)?([A-Za-z0-9_./+\\-]+\\.[A-Za-z0-9_+]+):(\\d+)(?::(\\d+))?"));
    if (auto m = stdRe.match(line); m.hasMatch()) {
        QString path = m.captured(1);
        if (!QFileInfo(path).isAbsolute() && !baseDir.isEmpty())
            path = QDir(baseDir).filePath(path);
        outFile = path;
        outLine = m.captured(2).toInt();
        outCol = m.captured(3).isEmpty() ? 0 : qMax(0, m.captured(3).toInt() - 1);
        return outLine > 0;
    }
    return false;
}
