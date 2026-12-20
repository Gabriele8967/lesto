#include "TerminalWidget.h"

#include "ThemeManager.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QVBoxLayout>

namespace {
// Limite byte in coda tra un flush e il successivo: se un processo stampa gigabyte al secondo,
// scartiamo i vecchi chunk intermedi per restare reattivi e fermarlo al primo clic.
constexpr int kMaxPendingBytes = 256 * 1024;
constexpr int kMaxFlushBytesPerTick = 64 * 1024;
} // namespace

TerminalWidget::TerminalWidget(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_droppedBanner = new QLabel;
    m_droppedBanner->setContentsMargins(8, 2, 8, 2);
    m_droppedBanner->hide();
    layout->addWidget(m_droppedBanner);

    m_view = new QPlainTextEdit;
    m_view->setReadOnly(true);
    m_view->setUndoRedoEnabled(false);
    m_view->setMaximumBlockCount(kMaxScrollbackLines);
    m_view->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_view->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSize(10);
    m_view->setFont(mono);
    m_view->installEventFilter(this);
    m_view->viewport()->installEventFilter(this);
    layout->addWidget(m_view, 1);

    m_flushTimer.setSingleShot(true);
    m_flushTimer.setInterval(20);
    connect(&m_flushTimer, &QTimer::timeout, this, &TerminalWidget::flushPendingOutput);

    connect(&m_pty, &PtyProcess::outputReady, this, &TerminalWidget::onPtyOutput);
    connect(&m_pty, &PtyProcess::finished, this, [this](int code, bool crashed) {
        flushPendingOutput();
        emit processFinished(code, crashed);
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
    m_view->setStyleSheet(QStringLiteral("QPlainTextEdit { background-color: %1; color: %2; border: none; }")
                              .arg(p.termBg.name(), p.termFg.name()));
    m_droppedBanner->setStyleSheet(QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3; font-size: 11px;")
                                       .arg(p.infoBannerBg.name(), p.infoBannerFg.name(), p.infoBannerBorder.name()));
    if (!m_curFg.isValid())
        m_curFg = p.termFg;
}

bool TerminalWidget::startProcess(const QString &program, const QStringList &args, const QString &workingDir,
                                  const QStringList &extraEnv)
{
    if (!workingDir.isEmpty())
        m_baseDir = workingDir;
    m_pendingRaw.clear();
    m_parseState = ParseState::Normal;
    m_escBuf.clear();
    m_curFg = QColor();
    m_curBg = QColor();
    m_curBold = false;
    m_curUnderline = false;

    const QFontMetrics fm(m_view->font());
    const int cols = qMax(40, m_view->viewport()->width() / qMax(1, fm.horizontalAdvance('M')));
    const int rows = qMax(10, m_view->viewport()->height() / qMax(1, fm.height()));
    return m_pty.start(program, args, workingDir, extraEnv, cols, rows);
}

void TerminalWidget::stopProcess()
{
    m_flushTimer.stop();
    m_pendingRaw.clear();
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
    m_pendingRaw.clear();
    m_droppedLines = 0;
    m_droppedBytesFromFlood = 0;
    m_view->clear();
    m_droppedBanner->hide();
}

void TerminalWidget::focusTerminal()
{
    m_view->setFocus();
}

QString TerminalWidget::plainText() const
{
    return m_view->toPlainText();
}

int TerminalWidget::visibleLineCount() const
{
    return m_view->blockCount();
}

void TerminalWidget::appendSystemMessage(const QString &text, bool isError)
{
    const ThemePalette &p = ThemeManager::instance().palette();
    QTextCursor c = m_view->textCursor();
    c.movePosition(QTextCursor::End);
    QTextCharFormat fmt;
    fmt.setForeground(isError ? p.errorFg : p.fgMuted);
    if (isError)
        fmt.setFontWeight(QFont::DemiBold);
    c.setCharFormat(fmt);
    if (m_view->document()->characterCount() > 1 && !m_view->toPlainText().endsWith('\n'))
        c.insertText(QStringLiteral("\n"));
    c.insertText(text + '\n');
    m_view->setTextCursor(c);
    m_view->ensureCursorVisible();
}

void TerminalWidget::onPtyOutput(const QByteArray &data)
{
    m_pendingRaw.append(data);
    if (m_pendingRaw.size() > kMaxPendingBytes) {
        const int excess = m_pendingRaw.size() - kMaxPendingBytes;
        const int cut = m_pendingRaw.indexOf('\n', excess);
        const int removeLen = (cut >= 0) ? (cut + 1) : excess;
        m_droppedLines += m_pendingRaw.left(removeLen).count('\n') + 1;
        m_droppedBytesFromFlood += removeLen;
        m_pendingRaw.remove(0, removeLen);
    }
    if (!m_flushTimer.isActive())
        m_flushTimer.start();
}

void TerminalWidget::flushPendingOutput()
{
    if (m_pendingRaw.isEmpty())
        return;

    const int take = qMin(m_pendingRaw.size(), kMaxFlushBytesPerTick);
    QByteArray chunk = m_pendingRaw.left(take);
    m_pendingRaw.remove(0, take);

    const int beforeBlocks = m_view->blockCount();
    const int newLinesInChunk = chunk.count('\n');

    m_view->setUpdatesEnabled(false);
    processAnsiChunk(chunk);
    m_view->setUpdatesEnabled(true);

    const int afterBlocks = m_view->blockCount();
    if (beforeBlocks + newLinesInChunk > kMaxScrollbackLines) {
        const int overflow = (beforeBlocks + newLinesInChunk) - afterBlocks;
        if (overflow > 0)
            m_droppedLines += overflow;
    }
    updateDroppedBanner();

    m_view->verticalScrollBar()->setValue(m_view->verticalScrollBar()->maximum());
    if (!m_pendingRaw.isEmpty())
        m_flushTimer.start();
}

void TerminalWidget::updateDroppedBanner()
{
    if (m_droppedLines > 0) {
        m_droppedBanner->setText(
            tr("Output troncato: %1 righe precedenti scartate (limite storico %2 righe).")
                .arg(m_droppedLines)
                .arg(kMaxScrollbackLines));
        m_droppedBanner->show();
    } else {
        m_droppedBanner->hide();
    }
}

void TerminalWidget::applySgr(const QString &params)
{
    const ThemePalette &p = ThemeManager::instance().palette();
    const QStringList parts = params.isEmpty() ? QStringList{QStringLiteral("0")} : params.split(';');
    for (int i = 0; i < parts.size(); ++i) {
        const int code = parts.at(i).toInt();
        if (code == 0) {
            m_curFg = QColor();
            m_curBg = QColor();
            m_curBold = false;
            m_curUnderline = false;
        } else if (code == 1) {
            m_curBold = true;
        } else if (code == 4) {
            m_curUnderline = true;
        } else if (code == 22) {
            m_curBold = false;
        } else if (code == 24) {
            m_curUnderline = false;
        } else if (code >= 30 && code <= 37) {
            m_curFg = p.termAnsi[size_t(code - 30)];
        } else if (code == 39) {
            m_curFg = QColor();
        } else if (code >= 90 && code <= 97) {
            m_curFg = p.termAnsi[size_t(8 + code - 90)];
        } else if (code >= 40 && code <= 47) {
            m_curBg = p.termAnsi[size_t(code - 40)];
        } else if (code == 49) {
            m_curBg = QColor();
        } else if (code == 38 && i + 4 < parts.size() && parts.at(i + 1) == QLatin1String("2")) {
            m_curFg = QColor(parts.at(i + 2).toInt(), parts.at(i + 3).toInt(), parts.at(i + 4).toInt());
            i += 4;
        } else if (code == 48 && i + 4 < parts.size() && parts.at(i + 1) == QLatin1String("2")) {
            m_curBg = QColor(parts.at(i + 2).toInt(), parts.at(i + 3).toInt(), parts.at(i + 4).toInt());
            i += 4;
        }
    }
}

void TerminalWidget::processAnsiChunk(const QByteArray &bytes)
{
    const ThemePalette &p = ThemeManager::instance().palette();
    QTextCursor cur = m_view->textCursor();
    cur.movePosition(QTextCursor::End);

    QByteArray textRun;
    auto flushText = [&] {
        if (textRun.isEmpty())
            return;
        QTextCharFormat fmt;
        fmt.setForeground(m_curFg.isValid() ? m_curFg : p.termFg);
        if (m_curBg.isValid())
            fmt.setBackground(m_curBg);
        fmt.setFontWeight(m_curBold ? QFont::Bold : QFont::Normal);
        fmt.setFontUnderline(m_curUnderline);
        cur.setCharFormat(fmt);
        cur.insertText(QString::fromUtf8(textRun));
        textRun.clear();
    };

    for (int i = 0; i < bytes.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(bytes.at(i));
        switch (m_parseState) {
        case ParseState::Normal:
            if (c == 0x1b) { // ESC
                flushText();
                m_parseState = ParseState::Esc;
                m_escBuf.clear();
            } else if (c == '\r') {
                // \r\n -> gestito come normale a capo; \r isolato sovrascrive la riga corrente
                if (i + 1 < bytes.size() && bytes.at(i + 1) == '\n') {
                    continue;
                }
                flushText();
                cur.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
                cur.removeSelectedText();
            } else if (c == '\b') {
                flushText();
                if (!cur.atBlockStart())
                    cur.deletePreviousChar();
            } else if (c == 0x07) {
                // BEL ignorato
            } else {
                textRun.append(char(c));
            }
            break;

        case ParseState::Esc:
            if (c == '[') {
                m_parseState = ParseState::Csi;
                m_escBuf.clear();
            } else if (c == ']') {
                m_parseState = ParseState::Osc;
                m_escBuf.clear();
            } else if (c == '(' || c == ')') {
                // Sequenza charset 3-byte: salta il byte successivo
                if (i + 1 < bytes.size())
                    ++i;
                m_parseState = ParseState::Normal;
            } else {
                m_parseState = ParseState::Normal;
            }
            break;

        case ParseState::Csi:
            if (c >= 0x40 && c <= 0x7e) {
                const QString params = QString::fromLatin1(m_escBuf);
                if (c == 'm') {
                    applySgr(params);
                } else if (c == 'K') {
                    // Erase line
                    cur.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
                    cur.removeSelectedText();
                } else if (c == 'J' && (params == QLatin1String("2") || params == QLatin1String("3"))) {
                    m_view->clear();
                    cur = m_view->textCursor();
                }
                m_parseState = ParseState::Normal;
            } else {
                m_escBuf.append(char(c));
                if (m_escBuf.size() > 64)
                    m_parseState = ParseState::Normal;
            }
            break;

        case ParseState::Osc:
            if (c == 0x07) {
                m_parseState = ParseState::Normal;
            } else if (c == '\\' && !m_escBuf.isEmpty() && m_escBuf.endsWith('\x1b')) {
                m_parseState = ParseState::Normal;
            } else {
                m_escBuf.append(char(c));
                if (m_escBuf.size() > 256)
                    m_parseState = ParseState::Normal;
            }
            break;
        }
    }
    flushText();
    m_view->setTextCursor(cur);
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

bool TerminalWidget::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_view->viewport() && e->type() == QEvent::MouseButtonRelease) {
        auto *me = static_cast<QMouseEvent *>(e);
        if (me->button() == Qt::LeftButton && !m_view->textCursor().hasSelection()) {
            const QTextCursor tc = m_view->cursorForPosition(me->pos());
            const QString lineText = tc.block().text();
            QString file;
            int line = 0, col = 0;
            if (parseErrorLocation(lineText, m_baseDir, file, line, col) && QFileInfo::exists(file)) {
                emit errorLocationClicked(file, line, col);
                return true;
            }
        }
    }

    if (obj == m_view && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        const auto mods = ke->modifiers();

        // Copia / Incolla (Ctrl+Shift+C / Ctrl+Shift+V)
        if ((mods & Qt::ControlModifier) && (mods & Qt::ShiftModifier)) {
            if (ke->key() == Qt::Key_C) {
                m_view->copy();
                return true;
            }
            if (ke->key() == Qt::Key_V) {
                if (m_pty.isRunning())
                    sendText(QApplication::clipboard()->text());
                return true;
            }
        }

        if (!m_pty.isRunning())
            return false;

        // Tasti di controllo standard
        if (mods == Qt::ControlModifier) {
            if (ke->key() == Qt::Key_C) {
                if (m_view->textCursor().hasSelection()) {
                    m_view->copy();
                } else {
                    m_pty.sendInterrupt();
                }
                return true;
            }
            if (ke->key() == Qt::Key_D) {
                sendRaw(QByteArray("\x04", 1));
                return true;
            }
            if (ke->key() == Qt::Key_Z) {
                sendRaw(QByteArray("\x1a", 1));
                return true;
            }
            if (ke->key() == Qt::Key_L) {
                sendRaw(QByteArray("\x0c", 1));
                return true;
            }
        }

        switch (ke->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter:
            sendRaw(QByteArray("\r", 1));
            return true;
        case Qt::Key_Backspace:
            sendRaw(QByteArray("\x7f", 1));
            return true;
        case Qt::Key_Tab:
            sendRaw(QByteArray("\t", 1));
            return true;
        case Qt::Key_Escape:
            sendRaw(QByteArray("\x1b", 1));
            return true;
        case Qt::Key_Up:
            sendRaw(QByteArray("\x1b[A", 3));
            return true;
        case Qt::Key_Down:
            sendRaw(QByteArray("\x1b[B", 3));
            return true;
        case Qt::Key_Right:
            sendRaw(QByteArray("\x1b[C", 3));
            return true;
        case Qt::Key_Left:
            sendRaw(QByteArray("\x1b[D", 3));
            return true;
        case Qt::Key_Home:
            sendRaw(QByteArray("\x1b[H", 3));
            return true;
        case Qt::Key_End:
            sendRaw(QByteArray("\x1b[F", 3));
            return true;
        case Qt::Key_Delete:
            sendRaw(QByteArray("\x1b[3~", 4));
            return true;
        default:
            if (!ke->text().isEmpty()) {
                sendText(ke->text());
                return true;
            }
            break;
        }
    }
    return QWidget::eventFilter(obj, e);
}

void TerminalWidget::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    syncPtySize();
}

void TerminalWidget::syncPtySize()
{
    if (!m_pty.isRunning())
        return;
    const QFontMetrics fm(m_view->font());
    const int cols = qMax(40, m_view->viewport()->width() / qMax(1, fm.horizontalAdvance('M')));
    const int rows = qMax(5, m_view->viewport()->height() / qMax(1, fm.height()));
    m_pty.resize(cols, rows);
}
