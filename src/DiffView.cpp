#include "DiffView.h"
#include "Icons.h"

#include "ThemeManager.h"

#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <vector>

DiffView::DiffView(QWidget *parent) : QPlainTextEdit(parent)
{
    setReadOnly(true);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSize(10);
    setFont(mono);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &DiffView::applyTheme);
}

QVector<DiffLine> DiffView::parseUnifiedDiff(const QString &unified)
{
    QVector<DiffLine> out;
    if (unified.trimmed().isEmpty())
        return out;
    const QStringList lines = unified.split('\n');
    for (const QString &l : lines) {
        if (l.startsWith(QLatin1String("@@"))) {
            out.push_back({DiffLine::HunkHeader, l});
        } else if (l.startsWith(QLatin1String("+++")) || l.startsWith(QLatin1String("---")) ||
                   l.startsWith(QLatin1String("diff --git")) || l.startsWith(QLatin1String("index "))) {
            out.push_back({DiffLine::SectionHeader, l});
        } else if (l.startsWith('+')) {
            out.push_back({DiffLine::Added, l});
        } else if (l.startsWith('-')) {
            out.push_back({DiffLine::Removed, l});
        } else {
            out.push_back({DiffLine::Context, l});
        }
    }
    return out;
}

QVector<DiffLine> DiffView::computeLineDiff(const QString &oldText, const QString &newText)
{
    const QStringList a = oldText.split('\n');
    const QStringList b = newText.split('\n');
    const int n = a.size();
    const int m = b.size();

    QVector<DiffLine> out;
    // Per file molto lunghi usa un confronto rapido basato su prefisso/suffisso comune
    if (n * m > 2000000) {
        int pref = 0;
        while (pref < n && pref < m && a[pref] == b[pref])
            ++pref;
        int suff = 0;
        while (suff < (n - pref) && suff < (m - pref) && a[n - 1 - suff] == b[m - 1 - suff])
            ++suff;
        if (pref > 0)
            out.push_back({DiffLine::HunkHeader, QStringLiteral("@@ … %1 righe iniziali identiche @@").arg(pref)});
        for (int i = pref; i < n - suff; ++i)
            out.push_back({DiffLine::Removed, '-' + a[i]});
        for (int j = pref; j < m - suff; ++j)
            out.push_back({DiffLine::Added, '+' + b[j]});
        if (suff > 0)
            out.push_back({DiffLine::HunkHeader, QStringLiteral("@@ … %1 righe finali identiche @@").arg(suff)});
        return out;
    }

    // LCS riga per riga
    std::vector<int> dp((n + 1) * (m + 1), 0);
    auto at = [&](int i, int j) -> int & { return dp[size_t(i) * (m + 1) + j]; };
    for (int i = n - 1; i >= 0; --i) {
        for (int j = m - 1; j >= 0; --j) {
            if (a[i] == b[j])
                at(i, j) = at(i + 1, j + 1) + 1;
            else
                at(i, j) = std::max(at(i + 1, j), at(i, j + 1));
        }
    }

    int i = 0, j = 0;
    while (i < n || j < m) {
        if (i < n && j < m && a[i] == b[j]) {
            out.push_back({DiffLine::Context, ' ' + a[i]});
            ++i;
            ++j;
        } else if (j < m && (i == n || at(i, j + 1) >= at(i + 1, j))) {
            out.push_back({DiffLine::Added, '+' + b[j]});
            ++j;
        } else {
            out.push_back({DiffLine::Removed, '-' + a[i]});
            ++i;
        }
    }
    return out;
}

void DiffView::setUnifiedDiff(const QString &title, const QString &stagedDiff, const QString &unstagedDiff)
{
    m_lines.clear();
    if (!title.isEmpty())
        m_lines.push_back({DiffLine::SectionHeader, title});

    if (!stagedDiff.trimmed().isEmpty()) {
        m_lines.push_back({DiffLine::HunkHeader, tr("=== Modifiche preparate (nell'indice) ===" )});
        m_lines.append(parseUnifiedDiff(stagedDiff));
    }
    if (!unstagedDiff.trimmed().isEmpty()) {
        m_lines.push_back({DiffLine::HunkHeader, tr("=== Modifiche ancora da preparare (cartella di lavoro) ===")});
        m_lines.append(parseUnifiedDiff(unstagedDiff));
    }
    if (stagedDiff.trimmed().isEmpty() && unstagedDiff.trimmed().isEmpty()) {
        m_lines.push_back({DiffLine::Context, tr("(Nessuna differenza testuale da mostrare)")});
    }
    renderLines();
}

void DiffView::setTextComparison(const QString &oldLabel, const QString &oldText,
                                 const QString &newLabel, const QString &newText)
{
    m_lines.clear();
    m_lines.push_back({DiffLine::SectionHeader, QStringLiteral("--- %1").arg(oldLabel)});
    m_lines.push_back({DiffLine::SectionHeader, QStringLiteral("+++ %1").arg(newLabel)});
    m_lines.append(computeLineDiff(oldText, newText));
    renderLines();
}

void DiffView::clearDiff()
{
    m_lines.clear();
    clear();
}

void DiffView::applyTheme()
{
    renderLines();
}

void DiffView::renderLines()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    setUpdatesEnabled(false);
    clear();
    QStringList texts;
    texts.reserve(m_lines.size());
    for (const DiffLine &dl : m_lines)
        texts << dl.text;
    setPlainText(texts.join('\n'));

    QList<QTextEdit::ExtraSelection> sels;
    QTextBlock blk = document()->begin();
    for (int i = 0; i < m_lines.size() && blk.isValid(); ++i, blk = blk.next()) {
        const DiffLine &dl = m_lines[i];
        QTextEdit::ExtraSelection es;
        es.cursor = QTextCursor(blk);
        es.cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        es.format.setProperty(QTextFormat::FullWidthSelection, true);
        switch (dl.kind) {
        case DiffLine::Added:
            es.format.setBackground(p.diffAddBg);
            es.format.setForeground(p.diffAddFg);
            break;
        case DiffLine::Removed:
            es.format.setBackground(p.diffDelBg);
            es.format.setForeground(p.diffDelFg);
            break;
        case DiffLine::HunkHeader:
            es.format.setBackground(p.diffHunkBg);
            es.format.setForeground(p.diffHunkFg);
            es.format.setFontWeight(QFont::DemiBold);
            break;
        case DiffLine::SectionHeader:
            es.format.setBackground(p.surfaceBg);
            es.format.setForeground(p.fgMuted);
            es.format.setFontWeight(QFont::DemiBold);
            break;
        case DiffLine::Context:
            es.format.setForeground(p.fg);
            break;
        }
        sels.append(es);
    }
    setExtraSelections(sels);
    setUpdatesEnabled(true);
}

GitDiffPane::GitDiffPane(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_header = new QWidget;
    auto *hl = new QHBoxLayout(m_header);
    hl->setContentsMargins(8, 3, 6, 3);
    m_title = new QLabel(tr("Differenze Git"));
    m_title->setStyleSheet(QStringLiteral("font-weight: 600;"));
    hl->addWidget(m_title, 1);
    auto *closeBtn = new QToolButton;
    Icons::bind(closeBtn, Icons::Id::Close);
    closeBtn->setToolTip(tr("Chiudi differenze"));
    connect(closeBtn, &QToolButton::clicked, this, &QWidget::hide);
    hl->addWidget(closeBtn);
    layout->addWidget(m_header);

    m_view = new DiffView;
    m_view->setMinimumWidth(260);
    layout->addWidget(m_view, 1);
}

void GitDiffPane::showGitDiff(const QString &relPath, const QString &stagedDiff, const QString &unstagedDiff)
{
    m_title->setText(tr("Differenze — %1").arg(relPath));
    m_view->setUnifiedDiff(relPath, stagedDiff, unstagedDiff);
    show();
}

void GitDiffPane::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_header->setStyleSheet(
        QStringLiteral("background: %1; border-bottom: 1px solid %2;").arg(p.panelBg.name(), p.border.name()));
    m_view->applyTheme();
}
