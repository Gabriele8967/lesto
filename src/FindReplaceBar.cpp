#include "FindReplaceBar.h"
#include "Icons.h"

#include "LatexEditor.h"
#include "PdfDocumentTab.h"
#include "PdfView.h"
#include "ThemeManager.h"

#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMetaObject>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QThreadPool>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cstring>

#ifdef LESTO_HAVE_PCRE2
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>
#endif

namespace {

inline unsigned char asciiLower(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

inline bool isAsciiOnly(const QByteArray &b)
{
    for (unsigned char c : b)
        if (c >= 0x80)
            return false;
    return true;
}

inline bool isAsciiWordByte(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

// Decodifica il codepoint UTF-8 che precede `pos` (per controllo confine parola Unicode).
char32_t prevUtf8Codepoint(const char *data, int pos)
{
    if (pos <= 0)
        return 0;
    int i = pos - 1;
    while (i > 0 && (static_cast<unsigned char>(data[i]) & 0xC0) == 0x80 && (pos - i) < 4)
        --i;
    const QString s = QString::fromUtf8(data + i, pos - i);
    if (s.isEmpty())
        return 0;
    const auto u = s.toUcs4();
    return u.isEmpty() ? 0 : u.back();
}

char32_t nextUtf8Codepoint(const char *data, int len, int pos)
{
    if (pos >= len)
        return 0;
    const unsigned char lead = static_cast<unsigned char>(data[pos]);
    int n = 1;
    if ((lead & 0xE0) == 0xC0)
        n = 2;
    else if ((lead & 0xF0) == 0xE0)
        n = 3;
    else if ((lead & 0xF8) == 0xF0)
        n = 4;
    n = qMin(n, len - pos);
    const QString s = QString::fromUtf8(data + pos, n);
    if (s.isEmpty())
        return 0;
    const auto u = s.toUcs4();
    return u.isEmpty() ? 0 : u.front();
}

inline bool isWordCodepoint(char32_t cp)
{
    if (cp == 0)
        return false;
    if (cp < 0x80)
        return isAsciiWordByte(static_cast<unsigned char>(cp));
    return QChar::isLetterOrNumber(cp) || cp == U'_';
}

inline bool checkWholeWordUtf8(const char *data, int totalLen, int start, int length)
{
    if (start > 0) {
        const unsigned char b = static_cast<unsigned char>(data[start - 1]);
        if (b < 0x80) {
            if (isAsciiWordByte(b))
                return false;
        } else if (isWordCodepoint(prevUtf8Codepoint(data, start))) {
            return false;
        }
    }
    const int end = start + length;
    if (end < totalLen) {
        const unsigned char b = static_cast<unsigned char>(data[end]);
        if (b < 0x80) {
            if (isAsciiWordByte(b))
                return false;
        } else if (isWordCodepoint(nextUtf8Codepoint(data, totalLen, end))) {
            return false;
        }
    }
    return true;
}

inline int nextUtf8Pos(const char *data, int len, int pos)
{
    if (pos >= len)
        return len;
    int p = pos + 1;
    while (p < len && (static_cast<unsigned char>(data[p]) & 0xC0) == 0x80)
        ++p;
    return p;
}

// Boyer-Moore-Horspool ASCII case-insensitive (O(n/m) tipico, zero allocazioni per match)
struct AsciiCaseInsensitiveBoyerMoore {
    QByteArray needleLower;
    std::array<int, 256> skip{};

    explicit AsciiCaseInsensitiveBoyerMoore(const QByteArray &q)
    {
        needleLower.resize(q.size());
        for (int i = 0; i < q.size(); ++i)
            needleLower[i] = static_cast<char>(asciiLower(static_cast<unsigned char>(q[i])));
        const int m = needleLower.size();
        skip.fill(m);
        for (int i = 0; i < m - 1; ++i)
            skip[static_cast<unsigned char>(needleLower[i])] = m - 1 - i;
    }

    int findIn(const char *hay, int hayLen, int from) const
    {
        const int m = needleLower.size();
        if (m <= 0 || from < 0 || from + m > hayLen)
            return -1;
        const auto *nd = reinterpret_cast<const unsigned char *>(needleLower.constData());
        const auto *h = reinterpret_cast<const unsigned char *>(hay);
        int i = from;
        const int limit = hayLen - m;
        while (i <= limit) {
            int j = m - 1;
            while (j >= 0 && asciiLower(h[i + j]) == nd[j])
                --j;
            if (j < 0)
                return i;
            i += skip[asciiLower(h[i + m - 1])];
        }
        return -1;
    }
};

inline int findLiteralCs(const char *hay, int hayLen, const char *needle, int needleLen, int from)
{
    if (needleLen <= 0 || from < 0 || from + needleLen > hayLen)
        return -1;
    const void *p = ::memmem(hay + from, size_t(hayLen - from), needle, size_t(needleLen));
    if (!p)
        return -1;
    return int(static_cast<const char *>(p) - hay);
}

QByteArray expandCapturedReplacement(const QByteArray &tpl,
                                     const QByteArray &subject,
                                     const QVector<QPair<int, int>> &groups)
{
    QByteArray out;
    out.reserve(tpl.size() + 16);
    for (int i = 0; i < tpl.size(); ++i) {
        const char c = tpl[i];
        if (c == '\\' && i + 1 < tpl.size()) {
            const char nx = tpl[i + 1];
            if (nx == 'n') {
                out.append('\n');
                ++i;
                continue;
            }
            if (nx == 't') {
                out.append('\t');
                ++i;
                continue;
            }
            if (nx == 'r') {
                out.append('\r');
                ++i;
                continue;
            }
            if (nx == '\\') {
                out.append('\\');
                ++i;
                continue;
            }
            if (nx >= '0' && nx <= '9') {
                const int idx = nx - '0';
                if (idx < groups.size() && groups[idx].first >= 0 && groups[idx].second >= groups[idx].first)
                    out.append(subject.constData() + groups[idx].first, groups[idx].second - groups[idx].first);
                ++i;
                continue;
            }
        }
        if (c == '$' && i + 1 < tpl.size()) {
            const char nx = tpl[i + 1];
            if (nx == '$') {
                out.append('$');
                ++i;
                continue;
            }
            if (nx == '&') {
                if (!groups.isEmpty() && groups[0].first >= 0 && groups[0].second >= groups[0].first)
                    out.append(subject.constData() + groups[0].first, groups[0].second - groups[0].first);
                ++i;
                continue;
            }
            if (nx >= '0' && nx <= '9') {
                const int idx = nx - '0';
                if (idx < groups.size() && groups[idx].first >= 0 && groups[idx].second >= groups[idx].first)
                    out.append(subject.constData() + groups[idx].first, groups[idx].second - groups[idx].first);
                ++i;
                continue;
            }
        }
        out.append(c);
    }
    return out;
}

#ifdef LESTO_HAVE_PCRE2

struct Pcre2Handle {
    pcre2_code *code = nullptr;
    pcre2_match_context *mctx = nullptr;
    pcre2_match_data *mdata = nullptr;

    ~Pcre2Handle()
    {
        if (mdata)
            pcre2_match_data_free(mdata);
        if (mctx)
            pcre2_match_context_free(mctx);
        if (code)
            pcre2_code_free(code);
    }
};

bool compilePcre2(const QByteArray &queryUtf8,
                  const EditorSearchOptions &opts,
                  bool literalMode,
                  Pcre2Handle &out,
                  QString &errOut)
{
    uint32_t cflags = PCRE2_UTF | PCRE2_UCP | PCRE2_MULTILINE;
    if (!opts.caseSensitive)
        cflags |= PCRE2_CASELESS;
    if (literalMode)
        cflags |= PCRE2_LITERAL;

    QByteArray pat = queryUtf8;
    if (!literalMode && opts.wholeWord) {
        // Verifica prima la sintassi del pattern grezzo così errori di parentesi non vengono mascherati
        int errCode = 0;
        PCRE2_SIZE errOff = 0;
        pcre2_code *check = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(queryUtf8.constData()),
                                          size_t(queryUtf8.size()), cflags, &errCode, &errOff, nullptr);
        if (!check) {
            PCRE2_UCHAR buf[256];
            pcre2_get_error_message(errCode, buf, sizeof(buf));
            errOut = QString::fromUtf8(reinterpret_cast<const char *>(buf));
            return false;
        }
        pcre2_code_free(check);
        pat = QByteArrayLiteral("\\b(?:") + queryUtf8 + QByteArrayLiteral(")\\b");
    }

    int errCode = 0;
    PCRE2_SIZE errOff = 0;
    out.code = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pat.constData()), size_t(pat.size()), cflags, &errCode,
                             &errOff, nullptr);
    if (!out.code) {
        PCRE2_UCHAR buf[256];
        pcre2_get_error_message(errCode, buf, sizeof(buf));
        errOut = QString::fromUtf8(reinterpret_cast<const char *>(buf));
        return false;
    }

    // JIT per ricerche velocissime su 10 MB (se non disponibile, fallback trasparente)
    pcre2_jit_compile(out.code, PCRE2_JIT_COMPLETE);

    out.mctx = pcre2_match_context_create(nullptr);
    if (out.mctx) {
        // Limiti severi contro catastrophic backtracking (es. (a+)+b su stringhe lunghe)
        pcre2_set_match_limit(out.mctx, 50000);
        pcre2_set_depth_limit(out.mctx, 1000);
        pcre2_set_heap_limit(out.mctx, 4096);
    }
    out.mdata = pcre2_match_data_create_from_pattern(out.code, nullptr);
    return out.mdata != nullptr;
}

bool isPcre2ComplexityError(int rc)
{
    return rc == PCRE2_ERROR_MATCHLIMIT || rc == PCRE2_ERROR_DEPTHLIMIT || rc == PCRE2_ERROR_HEAPLIMIT;
}

#endif // LESTO_HAVE_PCRE2

} // namespace

// ------------------------------------------------------------------ EditorSearchEngine

EditorSearchResult EditorSearchEngine::search(const QByteArray &textUtf8,
                                              const QByteArray &queryUtf8,
                                              const EditorSearchOptions &opts,
                                              int cursorBytePos,
                                              const std::shared_ptr<std::atomic<bool>> &cancelFlag,
                                              const std::function<void(EditorSearchMatch)> &onFirstMatch)
{
    EditorSearchResult res;
    if (queryUtf8.isEmpty() || textUtf8.isEmpty())
        return res;

    auto cancelled = [&]() -> bool { return cancelFlag && cancelFlag->load(std::memory_order_relaxed); };
    const char *hay = textUtf8.constData();
    const int hayLen = textUtf8.size();
    const int clampedCursor = qBound(0, cursorBytePos, hayLen);

    // 1) Percorso ultra-veloce per ricerche letterali (case-sensitive o ASCII case-insensitive)
    if (!opts.regex && (opts.caseSensitive || isAsciiOnly(queryUtf8))) {
        const int qLen = queryUtf8.size();
        const char *qPtr = queryUtf8.constData();
        std::unique_ptr<AsciiCaseInsensitiveBoyerMoore> bm;
        if (!opts.caseSensitive)
            bm = std::make_unique<AsciiCaseInsensitiveBoyerMoore>(queryUtf8);

        auto findNextFrom = [&](int pos) -> int {
            while (pos >= 0 && pos + qLen <= hayLen) {
                const int hit = opts.caseSensitive ? findLiteralCs(hay, hayLen, qPtr, qLen, pos)
                                                   : bm->findIn(hay, hayLen, pos);
                if (hit < 0)
                    return -1;
                if (!opts.wholeWord || checkWholeWordUtf8(hay, hayLen, hit, qLen))
                    return hit;
                pos = hit + 1;
            }
            return -1;
        };

        // Primo risultato immediato a partire dal cursore (con wrap-around)
        bool notifiedFirst = false;
        if (onFirstMatch) {
            int first = findNextFrom(clampedCursor);
            if (first < 0 && clampedCursor > 0) {
                const int wrapped = findNextFrom(0);
                if (wrapped >= 0 && wrapped < clampedCursor)
                    first = wrapped;
            }
            if (first >= 0) {
                onFirstMatch({first, qLen});
                notifiedFirst = true;
            }
        }

        // Scansione completa per conteggio + evidenziazione viewport
        int pos = 0;
        int iter = 0;
        while (pos + qLen <= hayLen) {
            if ((++iter & 0x3FF) == 0 && cancelled())
                return res;
            const int hit = findNextFrom(pos);
            if (hit < 0)
                break;
            if (!notifiedFirst && onFirstMatch) {
                onFirstMatch({hit, qLen});
                notifiedFirst = true;
            }
            ++res.totalCount;
            if (res.matches.size() < kMaxStoredMatches)
                res.matches.push_back({hit, qLen});
            else
                res.capped = true;
            pos = hit + qLen;
        }
        return res;
    }

#ifdef LESTO_HAVE_PCRE2
    // 2) Percorso PCRE2-8 UTF-8 JIT con limiti rigorosi anti-regex patologiche
    //    (usato per tutte le regex e per ricerche letterali Unicode case-insensitive)
    Pcre2Handle rx;
    QString err;
    const bool literalMode = !opts.regex;
    if (!compilePcre2(queryUtf8, opts, literalMode, rx, err)) {
        res.invalidRegex = true;
        res.errorMessage = err;
        return res;
    }

    QElapsedTimer budget;
    budget.start();

    auto matchFrom = [&](int from, EditorSearchMatch &outMatch) -> int {
        int pos = from;
        while (pos <= hayLen) {
            if (cancelled())
                return -2;
            if (budget.elapsed() > kRegexTimeBudgetMs) {
                res.complexityLimitHit = true;
                res.errorMessage = QObject::tr("Espressione regolare troppo complessa");
                return -3;
            }
            const int rc = pcre2_match(rx.code, reinterpret_cast<PCRE2_SPTR>(hay), size_t(hayLen), size_t(pos),
                                       PCRE2_NO_UTF_CHECK, rx.mdata, rx.mctx);
            if (rc == PCRE2_ERROR_NOMATCH)
                return 0;
            if (isPcre2ComplexityError(rc)) {
                res.complexityLimitHit = true;
                res.errorMessage = QObject::tr("Espressione regolare troppo complessa");
                return -3;
            }
            if (rc < 0)
                return 0;
            const PCRE2_SIZE *ov = pcre2_get_ovector_pointer(rx.mdata);
            const int mStart = int(ov[0]);
            const int mLen = int(ov[1] - ov[0]);
            if (literalMode && opts.wholeWord && !checkWholeWordUtf8(hay, hayLen, mStart, mLen)) {
                pos = nextUtf8Pos(hay, hayLen, mStart);
                continue;
            }
            outMatch = {mStart, mLen};
            return 1;
        }
        return 0;
    };

    // Primo risultato immediato a partire dal cursore
    bool notifiedFirst = false;
    if (onFirstMatch) {
        EditorSearchMatch first;
        int st = matchFrom(clampedCursor, first);
        if (st == 0 && clampedCursor > 0) {
            EditorSearchMatch wrapped;
            st = matchFrom(0, wrapped);
            if (st == 1 && wrapped.start < clampedCursor)
                first = wrapped;
            else if (st == 1)
                st = 0;
        }
        if (st == -3)
            return res;
        if (st == -2)
            return res;
        if (st == 1) {
            onFirstMatch(first);
            notifiedFirst = true;
        }
    }

    int pos = 0;
    int iter = 0;
    while (pos <= hayLen) {
        if ((++iter & 0xFF) == 0 && cancelled())
            return res;
        EditorSearchMatch m;
        const int st = matchFrom(pos, m);
        if (st <= 0)
            break;
        if (!notifiedFirst && onFirstMatch) {
            onFirstMatch(m);
            notifiedFirst = true;
        }
        ++res.totalCount;
        if (res.matches.size() < kMaxStoredMatches)
            res.matches.push_back(m);
        else
            res.capped = true;
        pos = (m.length > 0) ? (m.start + m.length) : nextUtf8Pos(hay, hayLen, m.start);
    }
    return res;
#else
    // Fallback portabile con QRegularExpression + budget tempo + cancellazione
    QString pattern = opts.regex ? QString::fromUtf8(queryUtf8) : QRegularExpression::escape(QString::fromUtf8(queryUtf8));
    if (opts.wholeWord)
        pattern = QStringLiteral("\\b(?:%1)\\b").arg(pattern);
    QRegularExpression::PatternOptions po =
        QRegularExpression::MultilineOption | QRegularExpression::UseUnicodePropertiesOption;
    if (!opts.caseSensitive)
        po |= QRegularExpression::CaseInsensitiveOption;
    QRegularExpression re(pattern, po);
    if (!re.isValid()) {
        res.invalidRegex = true;
        res.errorMessage = re.errorString();
        return res;
    }

    const QString textStr = QString::fromUtf8(textUtf8);
    QVector<int> utf16ToByte(textStr.size() + 1);
    int bOff = 0;
    for (int i = 0; i < textStr.size(); ++i) {
        utf16ToByte[i] = bOff;
        const ushort u = textStr.at(i).unicode();
        if (u < 0x80)
            bOff += 1;
        else if (u < 0x800)
            bOff += 2;
        else if (u >= 0xD800 && u <= 0xDBFF && i + 1 < textStr.size()) {
            utf16ToByte[++i] = bOff;
            bOff += 4;
        } else
            bOff += 3;
    }
    utf16ToByte[textStr.size()] = hayLen;

    QElapsedTimer budget;
    budget.start();
    bool notifiedFirst = false;
    int uPos = 0;
    while (uPos <= textStr.size()) {
        if (cancelled())
            return res;
        if (budget.elapsed() > kRegexTimeBudgetMs) {
            res.complexityLimitHit = true;
            res.errorMessage = QObject::tr("Espressione regolare troppo complessa");
            return res;
        }
        const QRegularExpressionMatch mm = re.match(textStr, uPos);
        if (!mm.hasMatch())
            break;
        const int bs = utf16ToByte[mm.capturedStart()];
        const int be = utf16ToByte[mm.capturedEnd()];
        const EditorSearchMatch m{bs, be - bs};
        if (!notifiedFirst && onFirstMatch) {
            onFirstMatch(m);
            notifiedFirst = true;
        }
        ++res.totalCount;
        if (res.matches.size() < kMaxStoredMatches)
            res.matches.push_back(m);
        else
            res.capped = true;
        uPos = (mm.capturedLength() > 0) ? mm.capturedEnd() : (mm.capturedStart() + 1);
    }
    return res;
#endif
}

QByteArray EditorSearchEngine::expandReplacement(const QByteArray &textUtf8,
                                                 const QByteArray &queryUtf8,
                                                 const EditorSearchOptions &opts,
                                                 const EditorSearchMatch &match,
                                                 const QByteArray &replacementUtf8)
{
    if (!opts.regex)
        return replacementUtf8;
    if (match.start < 0 || match.length < 0 || match.start + match.length > textUtf8.size())
        return replacementUtf8;

#ifdef LESTO_HAVE_PCRE2
    Pcre2Handle rx;
    QString err;
    if (!compilePcre2(queryUtf8, opts, false, rx, err))
        return replacementUtf8;
    const int rc = pcre2_match(rx.code, reinterpret_cast<PCRE2_SPTR>(textUtf8.constData()), size_t(textUtf8.size()),
                               size_t(match.start), PCRE2_ANCHORED | PCRE2_NO_UTF_CHECK, rx.mdata, rx.mctx);
    if (rc <= 0)
        return replacementUtf8;
    const PCRE2_SIZE *ov = pcre2_get_ovector_pointer(rx.mdata);
    QVector<QPair<int, int>> groups;
    groups.reserve(rc);
    for (int i = 0; i < rc; ++i) {
        if (ov[2 * i] == PCRE2_UNSET || ov[2 * i + 1] == PCRE2_UNSET)
            groups.push_back({-1, -1});
        else
            groups.push_back({int(ov[2 * i]), int(ov[2 * i + 1])});
    }
    return expandCapturedReplacement(replacementUtf8, textUtf8, groups);
#else
    QString pat = QString::fromUtf8(queryUtf8);
    if (opts.wholeWord)
        pat = QStringLiteral("\\b(?:%1)\\b").arg(pat);
    QRegularExpression::PatternOptions po =
        QRegularExpression::MultilineOption | QRegularExpression::UseUnicodePropertiesOption;
    if (!opts.caseSensitive)
        po |= QRegularExpression::CaseInsensitiveOption;
    QRegularExpression re(pat, po);
    if (!re.isValid())
        return replacementUtf8;
    const QString slice = QString::fromUtf8(textUtf8.constData() + match.start, match.length);
    const QRegularExpressionMatch mm = re.match(slice);
    if (!mm.hasMatch())
        return replacementUtf8;
    QVector<QPair<int, int>> groups;
    const QByteArray sliceUtf8 = slice.toUtf8();
    for (int i = 0; i <= mm.lastCapturedIndex(); ++i) {
        if (mm.capturedStart(i) < 0)
            groups.push_back({-1, -1});
        else {
            const int s = slice.left(mm.capturedStart(i)).toUtf8().size();
            const int e = s + mm.captured(i).toUtf8().size();
            groups.push_back({s, e});
        }
    }
    return expandCapturedReplacement(replacementUtf8, sliceUtf8, groups);
#endif
}

// ------------------------------------------------------------------ FindReplaceBar

FindReplaceBar::FindReplaceBar(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("FindReplaceBar"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 5, 8, 5);
    root->setSpacing(4);

    // Riga 1: Trova
    auto *findRow = new QHBoxLayout;
    findRow->setContentsMargins(0, 0, 0, 0);
    findRow->setSpacing(4);

    m_toggleReplaceBtn = new QToolButton;
    Icons::bind(m_toggleReplaceBtn, Icons::Id::ChevronRight);
    m_toggleReplaceBtn->setToolTip(tr("Mostra / nascondi Sostituisci (Ctrl+H)"));
    m_toggleReplaceBtn->setAutoRaise(true);
    m_toggleReplaceBtn->setFixedSize(22, 24);
    connect(m_toggleReplaceBtn, &QToolButton::clicked, this, [this] { setReplaceMode(!m_replaceMode); });
    findRow->addWidget(m_toggleReplaceBtn);

    m_findEdit = new QLineEdit;
    m_findEdit->setPlaceholderText(tr("Trova nel file…"));
    m_findEdit->setMinimumWidth(200);
    m_findEdit->setClearButtonEnabled(true);
    Icons::bindClearButton(m_findEdit);
    m_findEdit->installEventFilter(this);
    connect(m_findEdit, &QLineEdit::textChanged, this, [this] { startAsyncSearch(true); });
    findRow->addWidget(m_findEdit, 1);

    auto makeToggle = [this](const QString &label, const QString &tip) {
        auto *b = new QToolButton;
        b->setText(label);
        b->setToolTip(tip);
        b->setCheckable(true);
        b->setAutoRaise(false);
        b->setMinimumWidth(28);
        connect(b, &QToolButton::toggled, this, [this] { startAsyncSearch(true); });
        return b;
    };
    m_caseBtn = makeToggle(QStringLiteral("Aa"), tr("Distingui maiuscole e minuscole (Alt+C)"));
    m_wordBtn = makeToggle(QStringLiteral("\\b"), tr("Solo parole intere (Alt+W)"));
    m_regexBtn = makeToggle(QStringLiteral(".*"), tr("Espressione regolare (Alt+R)"));
    findRow->addWidget(m_caseBtn);
    findRow->addWidget(m_wordBtn);
    findRow->addWidget(m_regexBtn);

    m_countLabel = new QLabel;
    m_countLabel->setMinimumWidth(105);
    m_countLabel->setAlignment(Qt::AlignCenter);
    findRow->addWidget(m_countLabel);

    m_prevBtn = new QToolButton;
    Icons::bind(m_prevBtn, Icons::Id::ArrowUp);
    m_prevBtn->setToolTip(tr("Precedente (Shift+F3)"));
    m_prevBtn->setAutoRaise(true);
    connect(m_prevBtn, &QToolButton::clicked, this, &FindReplaceBar::findPrevious);
    findRow->addWidget(m_prevBtn);

    m_nextBtn = new QToolButton;
    Icons::bind(m_nextBtn, Icons::Id::ArrowDown);
    m_nextBtn->setToolTip(tr("Successivo (F3)"));
    m_nextBtn->setAutoRaise(true);
    connect(m_nextBtn, &QToolButton::clicked, this, &FindReplaceBar::findNext);
    findRow->addWidget(m_nextBtn);

    m_closeBtn = new QToolButton;
    Icons::bind(m_closeBtn, Icons::Id::Close);
    m_closeBtn->setToolTip(tr("Chiudi (Esc)"));
    m_closeBtn->setAutoRaise(true);
    connect(m_closeBtn, &QToolButton::clicked, this, &FindReplaceBar::closeBar);
    findRow->addWidget(m_closeBtn);

    root->addLayout(findRow);

    // Riga 2: Sostituisci (nascosta in modalità solo Trova)
    m_replaceRow = new QWidget;
    auto *repLayout = new QHBoxLayout(m_replaceRow);
    repLayout->setContentsMargins(26, 0, 0, 0);
    repLayout->setSpacing(4);

    m_replaceEdit = new QLineEdit;
    m_replaceEdit->setPlaceholderText(tr("Sostituisci con…"));
    m_replaceEdit->setMinimumWidth(200);
    m_replaceEdit->installEventFilter(this);
    repLayout->addWidget(m_replaceEdit, 1);

    m_replaceBtn = new QPushButton(tr("Sostituisci"));
    connect(m_replaceBtn, &QPushButton::clicked, this, &FindReplaceBar::replaceOne);
    repLayout->addWidget(m_replaceBtn);

    m_replaceAllBtn = new QPushButton(tr("Sostituisci tutto"));
    connect(m_replaceAllBtn, &QPushButton::clicked, this, &FindReplaceBar::replaceAll);
    repLayout->addWidget(m_replaceAllBtn);

    m_replaceRow->hide();
    root->addWidget(m_replaceRow);

    // Ordine di tabulazione logico in tutta la barra (Tab da Trova va subito a Sostituisci se visibile).
    for (QWidget *w : {static_cast<QWidget *>(m_toggleReplaceBtn), static_cast<QWidget *>(m_caseBtn),
                       static_cast<QWidget *>(m_wordBtn), static_cast<QWidget *>(m_regexBtn),
                       static_cast<QWidget *>(m_prevBtn), static_cast<QWidget *>(m_nextBtn),
                       static_cast<QWidget *>(m_closeBtn), static_cast<QWidget *>(m_replaceBtn),
                       static_cast<QWidget *>(m_replaceAllBtn)}) {
        w->setFocusPolicy(Qt::StrongFocus);
        w->installEventFilter(this);
    }
    setTabOrder(m_toggleReplaceBtn, m_findEdit);
    setTabOrder(m_findEdit, m_replaceEdit);
    setTabOrder(m_replaceEdit, m_replaceBtn);
    setTabOrder(m_replaceBtn, m_replaceAllBtn);
    setTabOrder(m_replaceAllBtn, m_caseBtn);
    setTabOrder(m_caseBtn, m_wordBtn);
    setTabOrder(m_wordBtn, m_regexBtn);
    setTabOrder(m_regexBtn, m_prevBtn);
    setTabOrder(m_prevBtn, m_nextBtn);
    setTabOrder(m_nextBtn, m_closeBtn);

    // Debounce su modifica editor: evita ricalcoli sincroni mentre l'utente digita (target ≤ 16 ms p95!)
    m_editReSearchTimer.setSingleShot(true);
    m_editReSearchTimer.setInterval(80);
    connect(&m_editReSearchTimer, &QTimer::timeout, this, [this] {
        if (isVisible() && m_editor && !m_findEdit->text().isEmpty())
            startAsyncSearch(false);
    });

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &FindReplaceBar::applyTheme);
    applyTheme();
    hide();
}

FindReplaceBar::~FindReplaceBar()
{
    cancelPendingSearch();
}

void FindReplaceBar::attachEditor(LatexEditor *editor)
{
    if (m_editor == editor) {
        updateReadOnlyState();
        return;
    }
    cancelPendingSearch();
    m_editReSearchTimer.stop();
    if (m_textConn)
        disconnect(m_textConn);
    if (m_viewportConn)
        disconnect(m_viewportConn);
    if (m_editor) {
        m_editor->removeEventFilter(this);
        m_editor->clearFindHighlights();
    }

    m_editor = editor;
    clearTextSnapshotCache();
    m_matches.clear();
    m_totalCount = 0;
    m_currentIndex = -1;
    m_provisionalFirst = {-1, 0};

    if (m_editor) {
        m_editor->installEventFilter(this);
        m_textConn = connect(m_editor, &LatexEditor::revisionChanged, this, [this](quint64) {
            clearTextSnapshotCache();
            if (isVisible() && !m_findEdit->text().isEmpty())
                m_editReSearchTimer.start();
        });
        m_viewportConn = connect(m_editor, &LatexEditor::viewportChanged, this, &FindReplaceBar::updateVisibleHighlights);
    }

    updateReadOnlyState();
    if (isVisible()) {
        if (m_editor && !m_findEdit->text().isEmpty())
            startAsyncSearch(false);
        else
            updateCountLabel();
    }
}

void FindReplaceBar::openForEditor(LatexEditor *editor, bool replaceMode)
{
    const bool wasVisible = isVisible();
    attachEditor(editor);
    setReplaceMode(replaceMode);

    bool copiedSelection = false;
    if (m_editor && m_editor->hasSelectedText()) {
        const QString sel = m_editor->selectedText();
        if (!sel.isEmpty() && !sel.contains('\n') && !sel.contains('\r') && sel.size() <= 200) {
            QSignalBlocker b(m_findEdit);
            m_findEdit->setText(sel);
            copiedSelection = true;
        }
    }

    show();
    updateReadOnlyState();
    if (replaceMode && wasVisible && !copiedSelection && !m_findEdit->text().isEmpty() && m_replaceEdit->isEnabled()) {
        m_replaceEdit->setFocus();
        m_replaceEdit->selectAll();
    } else {
        m_findEdit->setFocus();
        m_findEdit->selectAll();
    }
    if (!m_findEdit->text().isEmpty())
        startAsyncSearch(true);
    else {
        if (m_editor)
            m_editor->clearFindHighlights();
        updateCountLabel();
    }
}

void FindReplaceBar::closeBar()
{
    cancelPendingSearch();
    m_editReSearchTimer.stop();
    clearTextSnapshotCache();
    if (m_editor)
        m_editor->clearFindHighlights();
    m_matches.clear();
    m_totalCount = 0;
    m_currentIndex = -1;
    m_provisionalFirst = {-1, 0};
    hide();
    if (m_editor) {
        m_editor->setFocus(Qt::OtherFocusReason);
        m_editor->SendScintilla(QsciScintillaBase::SCI_SETFOCUS, 1);
    }
    emit closed();
}

void FindReplaceBar::setReplaceMode(bool on)
{
    m_replaceMode = on;
    m_replaceRow->setVisible(on);
    Icons::bind(m_toggleReplaceBtn, on ? Icons::Id::ChevronDown : Icons::Id::ChevronRight);
    updateReadOnlyState();
}

EditorSearchOptions FindReplaceBar::currentOptions() const
{
    EditorSearchOptions o;
    o.caseSensitive = m_caseBtn->isChecked();
    o.wholeWord = m_wordBtn->isChecked();
    o.regex = m_regexBtn->isChecked();
    return o;
}

void FindReplaceBar::cancelPendingSearch()
{
    ++m_searchGen;
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
    m_searchRunning = false;
}

QByteArray FindReplaceBar::editorUtf8Snapshot()
{
    if (!m_editor)
        return {};
    const quint64 rev = m_editor->revision();
    if (m_cachedTextEditor == m_editor && m_cachedTextRev == rev && !m_cachedTextUtf8.isEmpty())
        return m_cachedTextUtf8;
    QByteArray utf8 = m_editor->utf8Text();
    // Mantiene la cache solo per file grandi (>= 64 KB) mentre la barra è aperta; rilasciata a chiusura/modifica.
    if (utf8.size() >= 65536 && isVisible()) {
        m_cachedTextEditor = m_editor;
        m_cachedTextRev = rev;
        m_cachedTextUtf8 = utf8;
    } else {
        clearTextSnapshotCache();
    }
    return utf8;
}

void FindReplaceBar::clearTextSnapshotCache()
{
    m_cachedTextEditor = nullptr;
    m_cachedTextRev = ~0ULL;
    m_cachedTextUtf8.clear();
    m_cachedTextUtf8.squeeze();
}

void FindReplaceBar::startAsyncSearch(bool jumpToNearest)
{
    cancelPendingSearch();
    m_invalidRegex = false;
    m_complexityLimitHit = false;
    m_errorMessage.clear();
    m_capped = false;
    m_provisionalFirst = {-1, 0};

    const QString qStr = m_findEdit->text();
    if (!m_editor || qStr.isEmpty()) {
        m_matches.clear();
        m_totalCount = 0;
        m_currentIndex = -1;
        if (m_editor)
            m_editor->clearFindHighlights();
        updateCountLabel();
        return;
    }

    const quint64 gen = m_searchGen;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_cancelFlag = cancel;
    m_searchRunning = true;

    const QByteArray textUtf8 = editorUtf8Snapshot();
    const QByteArray queryUtf8 = qStr.toUtf8();
    const EditorSearchOptions opts = currentOptions();
    const auto selRange = m_editor->selectionByteRange();
    // Quando cerchiamo a partire dalla selezione corrente, partiamo dall'inizio selezione per non saltarla
    const int originPos = (selRange.second > selRange.first) ? selRange.first : m_editor->cursorPosition();

    QPointer<FindReplaceBar> guard(this);
    QThreadPool::globalInstance()->start([guard, gen, cancel, textUtf8, queryUtf8, opts, originPos, jumpToNearest] {
        auto onFirst = [guard, gen, cancel, jumpToNearest](EditorSearchMatch first) {
            if (cancel->load(std::memory_order_relaxed) || !guard)
                return;
            QMetaObject::invokeMethod(
                guard, [guard, gen, first, jumpToNearest] {
                    if (guard)
                        guard->onFirstMatchAsync(gen, first, jumpToNearest);
                },
                Qt::QueuedConnection);
        };

        EditorSearchResult res = EditorSearchEngine::search(textUtf8, queryUtf8, opts, originPos, cancel, onFirst);
        if (cancel->load(std::memory_order_relaxed) || !guard)
            return;
        QMetaObject::invokeMethod(
            guard, [guard, gen, res = std::move(res), jumpToNearest, originPos]() mutable {
                if (guard)
                    guard->onSearchCompletedAsync(gen, std::move(res), jumpToNearest, originPos);
            },
            Qt::QueuedConnection);
    });
}

void FindReplaceBar::onFirstMatchAsync(quint64 gen, EditorSearchMatch match, bool jumpToNearest)
{
    if (gen != m_searchGen || !m_editor || !isVisible())
        return;
    m_provisionalFirst = match;
    if (jumpToNearest) {
        m_editor->selectByteRange(match.start, match.length);
        m_editor->setFindHighlights({{match.start, match.length}}, match.start, match.length);
    }
    emit firstMatchLocated(gen, match.start, match.length);
}

void FindReplaceBar::onSearchCompletedAsync(quint64 gen,
                                            EditorSearchResult result,
                                            bool jumpToNearest,
                                            int originCursorPos)
{
    if (gen != m_searchGen)
        return;
    m_searchRunning = false;
    m_matches = std::move(result.matches);
    m_totalCount = result.totalCount;
    m_capped = result.capped;
    m_invalidRegex = result.invalidRegex;
    m_complexityLimitHit = result.complexityLimitHit;
    m_errorMessage = result.errorMessage;
    m_provisionalFirst = {-1, 0};

    if (!m_editor || !isVisible()) {
        emit searchFinished(gen, m_totalCount, m_invalidRegex || m_complexityLimitHit);
        return;
    }

    if (m_matches.isEmpty()) {
        m_currentIndex = -1;
        m_editor->clearFindHighlights();
    } else {
        m_currentIndex = findNearestMatchIndex(originCursorPos, true);
        if (jumpToNearest && m_currentIndex >= 0)
            m_editor->selectByteRange(m_matches[m_currentIndex].start, m_matches[m_currentIndex].length);
        updateVisibleHighlights();
    }
    updateCountLabel();
    updateReadOnlyState();
    emit searchFinished(gen, m_totalCount, m_invalidRegex || m_complexityLimitHit);
}

int FindReplaceBar::findNearestMatchIndex(int bytePos, bool forward) const
{
    if (m_matches.isEmpty())
        return -1;
    auto it = std::lower_bound(m_matches.begin(), m_matches.end(), bytePos,
                               [](const EditorSearchMatch &m, int pos) { return m.start < pos; });
    if (forward) {
        if (it == m_matches.end())
            return 0;
        return int(it - m_matches.begin());
    }
    if (it == m_matches.begin())
        return m_matches.size() - 1;
    return int(it - m_matches.begin()) - 1;
}

void FindReplaceBar::selectMatchAtIndex(int index, bool scroll)
{
    if (!m_editor || m_matches.isEmpty())
        return;
    const int n = m_matches.size();
    m_currentIndex = ((index % n) + n) % n;
    const EditorSearchMatch &m = m_matches[m_currentIndex];
    if (scroll)
        m_editor->selectByteRange(m.start, m.length);
    updateVisibleHighlights();
    updateCountLabel();
}

void FindReplaceBar::findNext()
{
    if (!m_editor)
        return;
    if (m_findEdit->text().isEmpty()) {
        openForEditor(m_editor, m_replaceMode);
        return;
    }
    if (!isVisible()) {
        show();
        updateReadOnlyState();
        startAsyncSearch(true);
        return;
    }
    if (m_matches.isEmpty())
        return;
    if (m_currentIndex < 0)
        selectMatchAtIndex(findNearestMatchIndex(m_editor->cursorPosition(), true), true);
    else
        selectMatchAtIndex(m_currentIndex + 1, true);
}

void FindReplaceBar::findPrevious()
{
    if (!m_editor)
        return;
    if (m_findEdit->text().isEmpty()) {
        openForEditor(m_editor, m_replaceMode);
        return;
    }
    if (!isVisible()) {
        show();
        updateReadOnlyState();
        startAsyncSearch(true);
        return;
    }
    if (m_matches.isEmpty())
        return;
    if (m_currentIndex < 0)
        selectMatchAtIndex(findNearestMatchIndex(m_editor->cursorPosition(), false), true);
    else
        selectMatchAtIndex(m_currentIndex - 1, true);
}

bool FindReplaceBar::replaceOne()
{
    if (!m_editor || m_editor->isReadOnly() || m_findEdit->text().isEmpty())
        return false;
    if (m_invalidRegex || m_complexityLimitHit)
        return false;

    // Se la ricerca asincrona è ancora in corso o non abbiamo match, sincronizza velocemente se piccolo
    if (m_matches.isEmpty()) {
        if (!m_searchRunning)
            return false;
        return false;
    }

    if (m_currentIndex < 0 || m_currentIndex >= m_matches.size()) {
        selectMatchAtIndex(findNearestMatchIndex(m_editor->cursorPosition(), true), true);
        return false;
    }

    const EditorSearchMatch cur = m_matches[m_currentIndex];
    const auto sel = m_editor->selectionByteRange();
    if (sel.first != cur.start || (sel.second - sel.first) != cur.length) {
        selectMatchAtIndex(m_currentIndex, true);
        return false;
    }

    const QByteArray textUtf8 = m_editor->utf8Text();
    const QByteArray rep = EditorSearchEngine::expandReplacement(
        textUtf8, m_findEdit->text().toUtf8(), currentOptions(), cur, m_replaceEdit->text().toUtf8());
    const int nextCursor = cur.start + rep.size();

    m_editReSearchTimer.stop();
    m_editor->replaceByteRange(cur.start, cur.length, rep);

    // Aggiorna la ricerca partendo dal punto subito dopo la sostituzione
    cancelPendingSearch();
    const QByteArray updatedUtf8 = m_editor->utf8Text();
    EditorSearchResult res =
        EditorSearchEngine::search(updatedUtf8, m_findEdit->text().toUtf8(), currentOptions(), nextCursor, nullptr);
    m_matches = std::move(res.matches);
    m_totalCount = res.totalCount;
    m_capped = res.capped;
    m_invalidRegex = res.invalidRegex;
    m_complexityLimitHit = res.complexityLimitHit;
    m_errorMessage = res.errorMessage;
    if (!m_matches.isEmpty()) {
        selectMatchAtIndex(findNearestMatchIndex(nextCursor, true), true);
    } else {
        m_currentIndex = -1;
        m_editor->clearFindHighlights();
        updateCountLabel();
    }
    return true;
}

int FindReplaceBar::replaceAll()
{
    if (!m_editor || m_editor->isReadOnly() || m_findEdit->text().isEmpty())
        return 0;
    if (m_invalidRegex || m_complexityLimitHit)
        return 0;

    m_editReSearchTimer.stop();
    cancelPendingSearch();

    const QByteArray textUtf8 = m_editor->utf8Text();
    const QByteArray queryUtf8 = m_findEdit->text().toUtf8();
    const QByteArray repTplUtf8 = m_replaceEdit->text().toUtf8();
    const EditorSearchOptions opts = currentOptions();

    EditorSearchResult res = EditorSearchEngine::search(textUtf8, queryUtf8, opts, 0, nullptr);
    if (res.invalidRegex || res.complexityLimitHit) {
        m_invalidRegex = res.invalidRegex;
        m_complexityLimitHit = res.complexityLimitHit;
        m_errorMessage = res.errorMessage;
        updateCountLabel();
        return 0;
    }
    if (res.matches.isEmpty())
        return 0;

    QVector<QPair<int, int>> ranges;
    QVector<QByteArray> replacements;
    ranges.reserve(res.matches.size());
    replacements.reserve(res.matches.size());
    for (const EditorSearchMatch &m : res.matches) {
        ranges.push_back({m.start, m.length});
        replacements.push_back(
            opts.regex ? EditorSearchEngine::expandReplacement(textUtf8, queryUtf8, opts, m, repTplUtf8) : repTplUtf8);
    }

    const int replaced = m_editor->replaceAllByteRanges(ranges, replacements);

    m_matches.clear();
    m_totalCount = 0;
    m_currentIndex = -1;
    m_editor->clearFindHighlights();
    updateCountLabel();
    if (replaced > 0) {
        m_countLabel->setText(replaced == 1 ? tr("1 sostituzione") : tr("%1 sostituzioni").arg(replaced));
    }
    return replaced;
}

void FindReplaceBar::updateVisibleHighlights()
{
    if (!m_editor || !isVisible())
        return;
    if (m_matches.isEmpty()) {
        if (m_provisionalFirst.start >= 0) {
            m_editor->setFindHighlights({{m_provisionalFirst.start, m_provisionalFirst.length}},
                                        m_provisionalFirst.start, m_provisionalFirst.length);
        } else {
            m_editor->clearFindHighlights();
        }
        return;
    }

    const auto [visStart, visEnd] = m_editor->visibleByteRange(40);
    auto it = std::lower_bound(m_matches.begin(), m_matches.end(), visStart,
                               [](const EditorSearchMatch &m, int pos) { return m.start + m.length < pos; });
    QVector<QPair<int, int>> visRanges;
    visRanges.reserve(128);
    for (; it != m_matches.end() && it->start <= visEnd; ++it)
        visRanges.push_back({it->start, it->length});

    int curStart = -1, curLen = 0;
    if (m_currentIndex >= 0 && m_currentIndex < m_matches.size()) {
        curStart = m_matches[m_currentIndex].start;
        curLen = m_matches[m_currentIndex].length;
    }
    m_editor->setFindHighlights(visRanges, curStart, curLen);
}

void FindReplaceBar::updateCountLabel()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    const QString query = m_findEdit->text();
    bool isErr = false;

    if (query.isEmpty()) {
        m_countLabel->clear();
    } else if (m_invalidRegex) {
        m_countLabel->setText(tr("Regex non valida"));
        m_countLabel->setToolTip(m_errorMessage);
        isErr = true;
    } else if (m_complexityLimitHit) {
        m_countLabel->setText(tr("Troppo complessa"));
        m_countLabel->setToolTip(m_errorMessage);
        isErr = true;
    } else if (m_totalCount == 0) {
        m_countLabel->setText(tr("Nessun risultato"));
        m_countLabel->setToolTip({});
        isErr = true;
    } else {
        const int cur = (m_currentIndex >= 0) ? (m_currentIndex + 1) : 1;
        m_countLabel->setText(m_capped ? tr("%1 di %2+").arg(cur).arg(m_totalCount)
                                       : tr("%1 di %2").arg(cur).arg(m_totalCount));
        m_countLabel->setToolTip({});
    }

    m_countLabel->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 12px; }")
                                    .arg(isErr ? p.errorFg.name() : p.fgMuted.name()));
    const bool hasNav = !m_matches.isEmpty();
    m_prevBtn->setEnabled(hasNav);
    m_nextBtn->setEnabled(hasNav);
}

void FindReplaceBar::updateReadOnlyState()
{
    const bool readOnly = !m_editor || m_editor->isReadOnly();
    const bool canReplace = !readOnly && !m_findEdit->text().isEmpty() && !m_invalidRegex && !m_complexityLimitHit;
    m_replaceEdit->setEnabled(!readOnly);
    m_replaceBtn->setEnabled(canReplace && !m_matches.isEmpty());
    m_replaceAllBtn->setEnabled(canReplace && !m_matches.isEmpty());
    const QString roTip = readOnly ? tr("File in sola lettura: sostituzione non consentita") : QString();
    m_replaceEdit->setToolTip(roTip);
    m_replaceBtn->setToolTip(readOnly ? roTip : tr("Sostituisci occorrenza corrente (Invio)"));
    m_replaceAllBtn->setToolTip(readOnly ? roTip : tr("Sostituisci tutte le occorrenze (Ctrl+Invio)"));
}

void FindReplaceBar::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    setStyleSheet(QStringLiteral(
                      "QWidget#FindReplaceBar { background: %1; border-bottom: 1px solid %2; }"
                      "QWidget#FindReplaceBar QLineEdit { background: %3; color: %4; border: 1px solid %2;"
                      "  border-radius: 3px; padding: 3px 6px; selection-background-color: %5; selection-color: %6; }"
                      "QWidget#FindReplaceBar QLineEdit:focus { border: 1px solid %7; }"
                      "QWidget#FindReplaceBar QLineEdit:disabled { color: %8; background: %1; }"
                      "QWidget#FindReplaceBar QToolButton { color: %4; background: transparent; border: 1px solid transparent;"
                      "  border-radius: 3px; padding: 2px 5px; }"
                      "QWidget#FindReplaceBar QToolButton:hover { background: %9; }"
                      "QWidget#FindReplaceBar QToolButton:focus { border: 1px solid %7; }"
                      "QWidget#FindReplaceBar QToolButton:checked { background: %7; color: %10; border: 1px solid %7; }"
                      "QWidget#FindReplaceBar QPushButton { background: %3; color: %4; border: 1px solid %2;"
                      "  border-radius: 3px; padding: 3px 10px; }"
                      "QWidget#FindReplaceBar QPushButton:hover { background: %9; }"
                      "QWidget#FindReplaceBar QPushButton:focus { border: 1px solid %7; }"
                      "QWidget#FindReplaceBar QPushButton:disabled { color: %8; }")
                      .arg(p.panelBg.name(), p.border.name(), p.surfaceBg.name(), p.fg.name(), p.selectionBg.name(),
                           p.selectionFg.name(), p.accentBg.name(), p.fgMuted.name(), p.hoverBg.name(),
                           p.accentFg.name()));
    updateCountLabel();
}

bool FindReplaceBar::eventFilter(QObject *watched, QEvent *event)
{
    if (isVisible() && watched != m_editor &&
        (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto *ke = static_cast<QKeyEvent *>(event);
        const Qt::KeyboardModifiers mods = ke->modifiers() & ~Qt::KeypadModifier;
        if (mods == Qt::AltModifier) {
            QToolButton *toggle = nullptr;
            if (ke->key() == Qt::Key_C)
                toggle = m_caseBtn;
            else if (ke->key() == Qt::Key_W)
                toggle = m_wordBtn;
            else if (ke->key() == Qt::Key_R)
                toggle = m_regexBtn;
            if (toggle) {
                if (event->type() == QEvent::ShortcutOverride) {
                    ke->accept();
                    return true;
                }
                toggle->toggle();
                ke->accept();
                return true;
            }
        }
    }
    if (event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape && isVisible()) {
            if (watched == m_editor && m_editor && (m_editor->completionVisible() || m_editor->snippetActive()))
                return false; // lascia che Esc chiuda prima il completamento o i campi modello
            closeBar();
            return true;
        }
        if (watched == m_findEdit && (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)) {
            if (ke->modifiers() & Qt::ShiftModifier)
                findPrevious();
            else
                findNext();
            return true;
        }
        if (watched == m_replaceEdit && (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)) {
            if (ke->modifiers() & Qt::ControlModifier)
                replaceAll();
            else
                replaceOne();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void FindReplaceBar::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        closeBar();
        return;
    }
    QWidget::keyPressEvent(event);
}

bool FindReplaceBar::focusNextPrevChild(bool next)
{
    const QList<QWidget *> chain = {
        m_findEdit,  m_replaceEdit, m_replaceBtn, m_replaceAllBtn, m_caseBtn,          m_wordBtn,
        m_regexBtn,  m_prevBtn,     m_nextBtn,    m_closeBtn,      m_toggleReplaceBtn,
    };
    QList<QWidget *> active;
    active.reserve(chain.size());
    for (QWidget *w : chain) {
        if (w && w->isVisible() && w->isEnabled() && (w->focusPolicy() & Qt::TabFocus))
            active.push_back(w);
    }
    if (active.isEmpty())
        return QWidget::focusNextPrevChild(next);

    QWidget *cur = QApplication::focusWidget();
    const int idx = active.indexOf(cur);
    const int nextIdx =
        (idx < 0) ? (next ? 0 : active.size() - 1) : ((idx + (next ? 1 : -1) + active.size()) % active.size());
    QWidget *target = active[nextIdx];
    target->setFocus(next ? Qt::TabFocusReason : Qt::BacktabFocusReason);
    if (auto *le = qobject_cast<QLineEdit *>(target))
        le->selectAll();
    return true;
}

// ------------------------------------------------------------------ GotoLineDialog

GotoLineDialog::GotoLineDialog(LatexEditor *editor, QWidget *parent)
    : QDialog(parent), m_editor(editor), m_maxLines(editor ? qMax(1, editor->lines()) : 1)
{
    setWindowTitle(tr("Vai alla riga"));
    setModal(true);
    setMinimumWidth(340);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);

    m_promptLabel = new QLabel(tr("Numero di riga (1–%1, opzionale riga:colonna):").arg(m_maxLines));
    layout->addWidget(m_promptLabel);

    m_input = new QLineEdit;
    int curLine = 0, curCol = 0;
    if (m_editor)
        m_editor->getCursorPosition(&curLine, &curCol);
    m_input->setText(QString::number(curLine + 1));
    m_input->selectAll();
    connect(m_input, &QLineEdit::textChanged, this, &GotoLineDialog::updateValidation);
    connect(m_input, &QLineEdit::returnPressed, this, &GotoLineDialog::onAccepted);
    layout->addWidget(m_input);

    m_errorLabel = new QLabel;
    m_errorLabel->hide();
    layout->addWidget(m_errorLabel);

    auto *btns = new QHBoxLayout;
    btns->addStretch(1);
    m_cancelBtn = new QPushButton(tr("Annulla"));
    connect(m_cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    btns->addWidget(m_cancelBtn);

    m_goBtn = new QPushButton(tr("Vai"));
    m_goBtn->setDefault(true);
    connect(m_goBtn, &QPushButton::clicked, this, &GotoLineDialog::onAccepted);
    btns->addWidget(m_goBtn);
    layout->addLayout(btns);

    applyTheme();
    updateValidation();
    m_input->setFocus();
}

bool GotoLineDialog::parseTarget(const QString &text, int maxLines, int &outLine1Based, int &outCol0Based)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return false;
    const QStringList parts = t.split(':');
    if (parts.size() > 2)
        return false;
    bool okLine = false;
    const int ln = parts[0].trimmed().toInt(&okLine);
    if (!okLine || ln < 1 || ln > qMax(1, maxLines))
        return false;
    int col0 = 0;
    if (parts.size() == 2 && !parts[1].trimmed().isEmpty()) {
        bool okCol = false;
        const int col1 = parts[1].trimmed().toInt(&okCol);
        if (!okCol || col1 < 1)
            return false;
        col0 = col1 - 1;
    }
    outLine1Based = ln;
    outCol0Based = col0;
    return true;
}

void GotoLineDialog::updateValidation()
{
    int ln = 0, col = 0;
    const bool valid = parseTarget(m_input->text(), m_maxLines, ln, col);
    m_goBtn->setEnabled(valid);
    if (!valid && !m_input->text().trimmed().isEmpty()) {
        m_errorLabel->setText(tr("Inserisci una riga compresa tra 1 e %1.").arg(m_maxLines));
        m_errorLabel->show();
    } else {
        m_errorLabel->hide();
    }
}

void GotoLineDialog::onAccepted()
{
    int ln = 0, col = 0;
    if (!parseTarget(m_input->text(), m_maxLines, ln, col))
        return;
    if (m_editor)
        m_editor->goToLine(ln, col);
    accept();
}

void GotoLineDialog::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    setStyleSheet(QStringLiteral(
                      "QDialog { background: %1; color: %2; }"
                      "QLabel { color: %2; }"
                      "QLineEdit { background: %3; color: %2; border: 1px solid %4; border-radius: 3px; padding: 4px 6px; }"
                      "QLineEdit:focus { border: 1px solid %5; }"
                      "QPushButton { background: %3; color: %2; border: 1px solid %4; border-radius: 3px; padding: 4px 12px; }"
                      "QPushButton:default { background: %5; color: %6; border: 1px solid %5; }"
                      "QPushButton:disabled { color: %7; }")
                      .arg(p.panelBg.name(), p.fg.name(), p.surfaceBg.name(), p.border.name(), p.accentBg.name(),
                           p.accentFg.name(), p.fgMuted.name()));
    m_errorLabel->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 12px; }").arg(p.errorFg.name()));
}

// ------------------------------------------------------------------ EditMenuController

EditMenuController::EditMenuController(QMenu *edit, Callbacks cb, QObject *parent)
    : QObject(parent), m_cb(std::move(cb))
{
    auto focusLineEdit = []() -> QLineEdit * { return qobject_cast<QLineEdit *>(QApplication::focusWidget()); };

    m_undoAct = edit->addAction(tr("Annulla"), this, [this, focusLineEdit] {
        if (QLineEdit *le = focusLineEdit()) {
            le->undo();
        } else if (LatexEditor *ed = m_cb.activeEditor(); ed && !ed->isReadOnly()) {
            ed->undo();
        }
    });
    m_undoAct->setShortcut(QKeySequence::Undo);

    m_redoAct = edit->addAction(tr("Ripeti"), this, [this, focusLineEdit] {
        if (QLineEdit *le = focusLineEdit()) {
            le->redo();
        } else if (LatexEditor *ed = m_cb.activeEditor(); ed && !ed->isReadOnly()) {
            ed->redo();
        }
    });
    m_redoAct->setShortcuts({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::Key_Y)});

    edit->addSeparator();

    m_cutAct = edit->addAction(tr("Taglia"), this, [this, focusLineEdit] {
        if (QLineEdit *le = focusLineEdit()) {
            le->cut();
        } else if (LatexEditor *ed = m_cb.activeEditor(); ed && !ed->isReadOnly()) {
            ed->cut();
        }
    });
    m_cutAct->setShortcut(QKeySequence::Cut);

    m_copyAct = edit->addAction(tr("Copia"), this, [this, focusLineEdit] {
        if (QLineEdit *le = focusLineEdit()) {
            le->copy();
        } else if (PdfDocumentTab *pdfTab = m_cb.activePdfTab ? m_cb.activePdfTab() : nullptr) {
            if (pdfTab->pdfView())
                pdfTab->pdfView()->copySelection();
        } else if (LatexEditor *ed = m_cb.activeEditor()) {
            ed->copy();
        }
    });
    m_copyAct->setShortcut(QKeySequence::Copy);

    m_pasteAct = edit->addAction(tr("Incolla"), this, [this, focusLineEdit] {
        if (QLineEdit *le = focusLineEdit()) {
            le->paste();
        } else if (LatexEditor *ed = m_cb.activeEditor(); ed && !ed->isReadOnly()) {
            ed->paste();
        }
    });
    m_pasteAct->setShortcut(QKeySequence::Paste);

    m_selectAllAct = edit->addAction(tr("Seleziona tutto"), this, [this, focusLineEdit] {
        if (QLineEdit *le = focusLineEdit()) {
            le->selectAll();
        } else if (LatexEditor *ed = m_cb.activeEditor()) {
            ed->selectAll();
        }
    });
    m_selectAllAct->setShortcut(QKeySequence::SelectAll);

    edit->addSeparator();

    m_findAct = edit->addAction(tr("Trova…"), this, [this] { m_cb.openFind(false); });
    m_findAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));

    m_replaceAct = edit->addAction(tr("Sostituisci…"), this, [this] { m_cb.openFind(true); });
    m_replaceAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_H));

    m_findNextAct = edit->addAction(tr("Trova successivo"), this, [this] { m_cb.findNext(); });
    m_findNextAct->setShortcut(QKeySequence(Qt::Key_F3));

    m_findPrevAct = edit->addAction(tr("Trova precedente"), this, [this] { m_cb.findPrev(); });
    m_findPrevAct->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F3));

    m_gotoLineAct = edit->addAction(tr("Vai alla riga…"), this, [this] { m_cb.openGotoLine(); });
    m_gotoLineAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));

    edit->addSeparator();

    edit->addAction(tr("Cerca file…"), this, [this] { m_cb.openQuickOpen(); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_P));
    edit->addAction(tr("Cerca nel progetto…"), this, [this] { m_cb.openProjectSearch(); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    edit->addAction(tr("Cambia linguaggio…"), this, [this] { m_cb.openLanguageSelector(); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_L));

    edit->addSeparator();

    m_commentAct = edit->addAction(tr("Commenta / scommenta riga"), this, [this] {
        if (LatexEditor *ed = m_cb.activeEditor(); ed && !ed->isReadOnly())
            ed->toggleComment();
    });
    m_commentAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Slash));

    m_autoCloseAct = edit->addAction(tr("Chiusura automatica parentesi e virgolette"));
    m_autoCloseAct->setCheckable(true);
    m_autoCloseAct->setChecked(QSettings().value(QStringLiteral("editor/autoClose"), true).toBool());
    connect(m_autoCloseAct, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("editor/autoClose"), on);
        m_cb.setAutoCloseAll(on);
    });

    connect(edit, &QMenu::aboutToShow, this, &EditMenuController::refreshEnabledState);
}

bool EditMenuController::isAutoCloseChecked() const
{
    return !m_autoCloseAct || m_autoCloseAct->isChecked();
}

void EditMenuController::refreshEnabledState()
{
    const bool clipHasText = QApplication::clipboard() && !QApplication::clipboard()->text().isEmpty();
    QLineEdit *le = qobject_cast<QLineEdit *>(QApplication::focusWidget());
    LatexEditor *ed = m_cb.activeEditor();
    PdfDocumentTab *pdfTab = m_cb.activePdfTab ? m_cb.activePdfTab() : nullptr;
    const bool ready = ed && m_cb.isActiveReady();
    const bool edWritable = ready && !ed->isReadOnly();

    if (le) {
        const bool w = !le->isReadOnly();
        m_undoAct->setEnabled(w && le->isUndoAvailable());
        m_redoAct->setEnabled(w && le->isRedoAvailable());
        m_cutAct->setEnabled(w && le->hasSelectedText());
        m_copyAct->setEnabled(le->hasSelectedText());
        m_pasteAct->setEnabled(w && clipHasText);
        m_selectAllAct->setEnabled(!le->text().isEmpty());
    } else if (pdfTab) {
        m_undoAct->setEnabled(false);
        m_redoAct->setEnabled(false);
        m_cutAct->setEnabled(false);
        m_copyAct->setEnabled(pdfTab->pdfView() && pdfTab->pdfView()->hasSelection());
        m_pasteAct->setEnabled(false);
        m_selectAllAct->setEnabled(false);
    } else {
        m_undoAct->setEnabled(edWritable && ed->isUndoAvailable());
        m_redoAct->setEnabled(edWritable && ed->isRedoAvailable());
        m_cutAct->setEnabled(edWritable && ed->hasSelectedText());
        m_copyAct->setEnabled(ready && ed->hasSelectedText());
        m_pasteAct->setEnabled(edWritable && clipHasText);
        m_selectAllAct->setEnabled(ready && ed->length() > 0);
    }

    const bool canFindOrGoto = ready || (pdfTab != nullptr);
    m_findAct->setEnabled(canFindOrGoto);
    m_findNextAct->setEnabled(canFindOrGoto);
    m_findPrevAct->setEnabled(canFindOrGoto);
    m_gotoLineAct->setEnabled(canFindOrGoto);
    m_replaceAct->setEnabled(edWritable);
    m_commentAct->setEnabled(edWritable);
}
