#include "MarkdownPreviewPane.h"

#include "Clock.h"
#include "CodeLexer.h"
#include "Icons.h"

#include <QAbstractTextDocumentLayout>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QImage>
#include <QLabel>
#include <QMetaObject>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QThreadPool>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kGuiSliceBudgetMs = 3.5;

quint64 fnv1a64(QStringView s)
{
    quint64 h = 14695981039346656037ULL;
    const QChar *data = s.constData();
    const qsizetype n = s.size();
    for (qsizetype i = 0; i < n; ++i) {
        const ushort u = data[i].unicode();
        h ^= quint64(u & 0xFF);
        h *= 1099511628211ULL;
        h ^= quint64(u >> 8);
        h *= 1099511628211ULL;
    }
    return h;
}

QThreadPool *markdownRenderPool()
{
    static QThreadPool pool;
    static const bool configured = [] {
        pool.setMaxThreadCount(2);
        pool.setExpiryTimeout(5000);
        return true;
    }();
    Q_UNUSED(configured);
    return &pool;
}

QFont markdownBaseFont()
{
    QFont f(QStringLiteral("sans-serif"));
    f.setPixelSize(14);
    return f;
}

void flushDocumentScrollRange(QTextDocument *doc)
{
    if (!doc)
        return;
    if (QAbstractTextDocumentLayout *lay = doc->documentLayout()) {
        const QSizeF sz = lay->documentSize();
        emit lay->documentSizeChanged(sz);
    }
}

QString htmlEscape(const QString &s)
{
    QString out;
    out.reserve(s.size() + 16);
    for (QChar c : s) {
        if (c == '&')
            out += QLatin1String("&amp;");
        else if (c == '<')
            out += QLatin1String("&lt;");
        else if (c == '>')
            out += QLatin1String("&gt;");
        else if (c == '"')
            out += QLatin1String("&quot;");
        else
            out += c;
    }
    return out;
}

QString slugifyHeading(const QString &text)
{
    QString slug;
    slug.reserve(text.size());
    bool lastDash = false;
    for (QChar c : text.toLower()) {
        if (c.isLetterOrNumber()) {
            slug += c;
            lastDash = false;
        } else if ((c.isSpace() || c == '-' || c == '_') && !slug.isEmpty() && !lastDash) {
            slug += '-';
            lastDash = true;
        }
    }
    while (slug.endsWith('-'))
        slug.chop(1);
    return slug.isEmpty() ? QStringLiteral("sezione") : slug;
}

bool isRemoteUrl(const QString &u)
{
    const QString low = u.trimmed().toLower();
    return low.startsWith(QLatin1String("http://")) || low.startsWith(QLatin1String("https://")) ||
           low.startsWith(QLatin1String("//")) || low.startsWith(QLatin1String("ftp://")) ||
           low.startsWith(QLatin1String("data:"));
}

bool hasExplicitScheme(const QString &u)
{
    const int colon = u.indexOf(':');
    if (colon <= 0)
        return false;
    for (int i = 0; i < colon; ++i) {
        const QChar c = u.at(i);
        if (!c.isLetterOrNumber() && c != '+' && c != '-' && c != '.')
            return false;
    }
    return true;
}

// Formattazione inline GFM: codice inline, immagini (locali vs remote bloccate),
// link, autolink, grassetto, corsivo, barrato — tutto escapato contro HTML/script.
QString renderInline(const QString &raw,
                     const QString &baseDir,
                     const QString &allowedRootCanon,
                     const ThemePalette &pal,
                     MarkdownRenderResult &res)
{
    QString out;
    out.reserve(raw.size() + 32);
    const int n = raw.size();
    int i = 0;

    while (i < n) {
        const QChar ch = raw.at(i);

        // Escape backslash Markdown (\*, \[, ecc.)
        if (ch == '\\' && i + 1 < n && QStringLiteral("\\`*_{}[]()#+-.!|~<>").contains(raw.at(i + 1))) {
            out += htmlEscape(QString(raw.at(i + 1)));
            i += 2;
            continue;
        }

        // Codice inline (`...` o ``...``)
        if (ch == '`') {
            int ticks = 0;
            while (i + ticks < n && raw.at(i + ticks) == '`')
                ++ticks;
            const QString delim(ticks, QLatin1Char('`'));
            const int end = raw.indexOf(delim, i + ticks);
            if (end > i + ticks) {
                QString code = raw.mid(i + ticks, end - (i + ticks));
                if (code.size() >= 2 && code.startsWith(' ') && code.endsWith(' '))
                    code = code.mid(1, code.size() - 2);
                out += QStringLiteral("<code>%1</code>").arg(htmlEscape(code));
                i = end + ticks;
                continue;
            }
        }

        // Immagine ![alt](url)
        if (ch == '!' && i + 1 < n && raw.at(i + 1) == '[') {
            const int closeBr = raw.indexOf(']', i + 2);
            if (closeBr > i + 1 && closeBr + 1 < n && raw.at(closeBr + 1) == '(') {
                const int closePar = raw.indexOf(')', closeBr + 2);
                if (closePar > closeBr + 1) {
                    const QString alt = raw.mid(i + 2, closeBr - (i + 2));
                    QString target = raw.mid(closeBr + 2, closePar - (closeBr + 2)).trimmed();
                    // Rimuove eventuale titolo opzionale: path "titolo"
                    if (const int sp = target.indexOf(' '); sp > 0 && !QFileInfo::exists(target))
                        target = target.left(sp).trimmed();
                    if (target.startsWith('<') && target.endsWith('>'))
                        target = target.mid(1, target.size() - 2);

                    if (isRemoteUrl(target) || hasExplicitScheme(target)) {
                        ++res.remoteImagesBlocked;
                        out += QStringLiteral(
                                   "<span style=\"display:inline-block;padding:2px 6px;border:1px solid %1;"
                                   "background:%2;color:%3;border-radius:3px;font-size:12px;\">[Immagine remota "
                                   "non caricata: %4]</span>")
                                   .arg(pal.border.name(), pal.surfaceBg.name(), pal.fgMuted.name(),
                                        htmlEscape(alt.isEmpty() ? target : alt));
                    } else if (!target.isEmpty()) {
                        const QString abs =
                            QFileInfo(target).isAbsolute()
                                ? QFileInfo(target).canonicalFilePath()
                                : (!baseDir.isEmpty() ? QFileInfo(QDir(baseDir).filePath(target)).canonicalFilePath()
                                                      : QString());
                        const bool insideSandbox =
                            !allowedRootCanon.isEmpty() && !abs.isEmpty() &&
                            (abs == allowedRootCanon || abs.startsWith(allowedRootCanon + QLatin1Char('/')));
                        if (!abs.isEmpty() && !insideSandbox) {
                            ++res.remoteImagesBlocked;
                            out += QStringLiteral(
                                       "<span style=\"display:inline-block;padding:2px 6px;border:1px solid %1;"
                                       "background:%2;color:%3;border-radius:3px;font-size:12px;\">[Immagine esterna "
                                       "non caricata: %4]</span>")
                                       .arg(pal.border.name(), pal.surfaceBg.name(), pal.fgMuted.name(),
                                            htmlEscape(alt.isEmpty() ? target : alt));
                        } else if (!abs.isEmpty() && QFileInfo(abs).isFile()) {
                            // Chiave legata al file (percorso + data di modifica), non alla posizione: cambiare il
                            // percorso o modificare l'immagine cambia l'HTML del blocco e quindi lo ridisegna, e le
                            // immagini dei rendering annidati (citazioni) non possono collidere con quelle esterne.
                            const QByteArray id = QCryptographicHash::hash(
                                (abs + QLatin1Char('\n') +
                                 QString::number(QFileInfo(abs).lastModified().toMSecsSinceEpoch()))
                                    .toUtf8(),
                                QCryptographicHash::Sha1);
                            const QString key = QStringLiteral("localimg:") + QString::fromLatin1(id.toHex().left(20));
                            res.localImages.insert(key, abs);
                            out += QStringLiteral("<img src=\"%1\" alt=\"%2\" />")
                                       .arg(key, htmlEscape(alt));
                        } else {
                            out += QStringLiteral(
                                       "<span style=\"padding:2px 6px;border:1px solid %1;color:%2;\">[Immagine non "
                                       "trovata: %3]</span>")
                                       .arg(pal.border.name(), pal.fgMuted.name(),
                                            htmlEscape(alt.isEmpty() ? target : alt));
                        }
                    }
                    i = closePar + 1;
                    continue;
                }
            }
        }

        // Link [testo](url)
        if (ch == '[') {
            const int closeBr = raw.indexOf(']', i + 1);
            if (closeBr > i && closeBr + 1 < n && raw.at(closeBr + 1) == '(') {
                const int closePar = raw.indexOf(')', closeBr + 2);
                if (closePar > closeBr + 1) {
                    const QString label = raw.mid(i + 1, closeBr - (i + 1));
                    QString href = raw.mid(closeBr + 2, closePar - (closeBr + 2)).trimmed();
                    if (const int sp = href.indexOf(' '); sp > 0)
                        href = href.left(sp).trimmed();
                    if (href.startsWith('<') && href.endsWith('>'))
                        href = href.mid(1, href.size() - 2);
                    out += QStringLiteral("<a href=\"%1\">%2</a>")
                               .arg(htmlEscape(href), renderInline(label, baseDir, allowedRootCanon, pal, res));
                    i = closePar + 1;
                    continue;
                }
            }
        }

        // Autolink <https://...> o <http://...>
        if (ch == '<') {
            const int gt = raw.indexOf('>', i + 1);
            if (gt > i + 1) {
                const QString inside = raw.mid(i + 1, gt - i - 1);
                if (inside.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
                    inside.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
                    const QString escUrl = htmlEscape(inside);
                    out += QStringLiteral("<a href=\"%1\">%1</a>").arg(escUrl);
                    i = gt + 1;
                    continue;
                }
            }
        }

        // Grassetto **...** o __...__
        if ((ch == '*' || ch == '_') && i + 1 < n && raw.at(i + 1) == ch) {
            const QString mark(2, ch);
            const int end = raw.indexOf(mark, i + 2);
            if (end > i + 2) {
                out += QStringLiteral("<strong>%1</strong>")
                           .arg(renderInline(raw.mid(i + 2, end - (i + 2)), baseDir, allowedRootCanon, pal, res));
                i = end + 2;
                continue;
            }
        }

        // Barrato ~~...~~
        if (ch == '~' && i + 1 < n && raw.at(i + 1) == '~') {
            const int end = raw.indexOf(QLatin1String("~~"), i + 2);
            if (end > i + 2) {
                out += QStringLiteral("<s>%1</s>")
                           .arg(renderInline(raw.mid(i + 2, end - (i + 2)), baseDir, allowedRootCanon, pal, res));
                i = end + 2;
                continue;
            }
        }

        // Corsivo *...* o _..._
        if (ch == '*' || (ch == '_' && (i == 0 || !raw.at(i - 1).isLetterOrNumber()))) {
            const int end = raw.indexOf(ch, i + 1);
            if (end > i + 1 && (ch == '*' || end + 1 >= n || !raw.at(end + 1).isLetterOrNumber())) {
                out += QStringLiteral("<em>%1</em>")
                           .arg(renderInline(raw.mid(i + 1, end - (i + 1)), baseDir, allowedRootCanon, pal, res));
                i = end + 1;
                continue;
            }
        }

        if (ch == '&')
            out += QLatin1String("&amp;");
        else if (ch == '<')
            out += QLatin1String("&lt;");
        else if (ch == '>')
            out += QLatin1String("&gt;");
        else if (ch == '"')
            out += QLatin1String("&quot;");
        else
            out += ch;
        ++i;
    }
    return out;
}

bool isTableSeparatorLine(const QString &line, QVector<QString> &alignsOut)
{
    QString t = line.trimmed();
    if (!t.contains('-'))
        return false;
    if (t.startsWith('|'))
        t = t.mid(1);
    if (t.endsWith('|'))
        t.chop(1);
    const QStringList cells = t.split('|');
    if (cells.isEmpty())
        return false;
    alignsOut.clear();
    for (const QString &raw : cells) {
        const QString c = raw.trimmed();
        if (c.isEmpty())
            return false;
        const bool leftC = c.startsWith(':');
        const bool rightC = c.endsWith(':');
        int dashes = 0;
        for (int k = (leftC ? 1 : 0); k < c.size() - (rightC ? 1 : 0); ++k) {
            if (c.at(k) != '-')
                return false;
            ++dashes;
        }
        if (dashes < 1)
            return false;
        if (leftC && rightC)
            alignsOut << QStringLiteral("center");
        else if (rightC)
            alignsOut << QStringLiteral("right");
        else
            alignsOut << QStringLiteral("left");
    }
    return true;
}

QStringList splitTableRow(const QString &line)
{
    QString t = line.trimmed();
    if (t.startsWith('|'))
        t = t.mid(1);
    if (t.endsWith('|'))
        t.chop(1);
    QStringList out;
    QString cur;
    for (int i = 0; i < t.size(); ++i) {
        if (t.at(i) == '\\' && i + 1 < t.size() && t.at(i + 1) == '|') {
            cur += '|';
            ++i;
        } else if (t.at(i) == '|') {
            out << cur.trimmed();
            cur.clear();
        } else {
            cur += t.at(i);
        }
    }
    out << cur.trimmed();
    return out;
}

bool isHorizontalRule(const QString &trimmed)
{
    if (trimmed.size() < 3)
        return false;
    const QChar c = trimmed.at(0);
    if (c != '-' && c != '*' && c != '_')
        return false;
    int count = 0;
    for (QChar ch : trimmed) {
        if (ch == c)
            ++count;
        else if (!ch.isSpace())
            return false;
    }
    return count >= 3;
}

bool matchUnorderedItem(const QString &line, int &indentOut, QString &bodyOut)
{
    int sp = 0;
    while (sp < line.size() && (line.at(sp) == ' ' || line.at(sp) == '\t'))
        sp += (line.at(sp) == '\t') ? 4 : 1;
    int pos = 0;
    while (pos < line.size() && (line.at(pos) == ' ' || line.at(pos) == '\t'))
        ++pos;
    if (pos + 1 < line.size() && (line.at(pos) == '-' || line.at(pos) == '*' || line.at(pos) == '+') &&
        line.at(pos + 1) == ' ') {
        indentOut = sp;
        bodyOut = line.mid(pos + 2);
        return true;
    }
    return false;
}

bool matchOrderedItem(const QString &line, int &indentOut, QString &bodyOut)
{
    int sp = 0;
    int pos = 0;
    while (pos < line.size() && (line.at(pos) == ' ' || line.at(pos) == '\t')) {
        sp += (line.at(pos) == '\t') ? 4 : 1;
        ++pos;
    }
    int d = pos;
    while (d < line.size() && line.at(d).isDigit())
        ++d;
    if (d > pos && d + 1 < line.size() && (line.at(d) == '.' || line.at(d) == ')') && line.at(d + 1) == ' ') {
        indentOut = sp;
        bodyOut = line.mid(d + 2);
        return true;
    }
    return false;
}

bool matchFenceStart(const QString &trimmed, QChar &fenceChar, int &fenceLen, QString &langOut)
{
    if (trimmed.size() < 3)
        return false;
    const QChar c = trimmed.at(0);
    if (c != '`' && c != '~')
        return false;
    int len = 0;
    while (len < trimmed.size() && trimmed.at(len) == c)
        ++len;
    if (len < 3)
        return false;
    const QString info = trimmed.mid(len).trimmed();
    if (c == '`' && info.contains('`'))
        return false;
    fenceChar = c;
    fenceLen = len;
    langOut = info.section(' ', 0, 0);
    return true;
}

MarkdownRenderResult renderMarkdownImpl(const QString &markdown,
                                        const QString &baseDir,
                                        const ThemePalette &p,
                                        const QVector<LanguageProfile> &profiles,
                                        const std::shared_ptr<std::atomic<bool>> &cancelFlag,
                                        const QString &allowedRootDir,
                                        bool allowChunking)
{
    MarkdownRenderResult res;
    auto cancelled = [&]() -> bool { return cancelFlag && cancelFlag->load(std::memory_order_relaxed); };
    const QString effectiveRoot = allowedRootDir.isEmpty() ? baseDir : allowedRootDir;
    const QString allowedRootCanon =
        effectiveRoot.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(effectiveRoot).canonicalFilePath());

    const QStringList lines = markdown.split('\n');
    const int n = lines.size();
    res.totalSourceLines = n;
    const bool largeDoc = allowChunking && (n > 600);

    QString body;
    body.reserve(markdown.size() * 2 + 512);
    QString curChunk;
    if (largeDoc)
        curChunk.reserve(8192);
    int chunkStartLine = 0;
    int chunkEndLine = 0;
    int chunkBlocks = 0;
    bool chunkComplex = false;

    auto flushChunk = [&] {
        if (!largeDoc || curChunk.isEmpty())
            return;
        body += curChunk;
        MarkdownChunk ch;
        ch.startLine0 = chunkStartLine;
        ch.endLine0 = chunkEndLine;
        ch.contentHash = fnv1a64(curChunk);
        ch.hasComplexContainer = chunkComplex;
        ch.html = std::move(curChunk);
        res.chunks.push_back(std::move(ch));
        curChunk.clear();
        curChunk.reserve(8192);
        chunkBlocks = 0;
        chunkComplex = false;
    };

    auto appendBlock = [&](int startLine0, int endLine0, const QString &blockHtml, bool /*isHeading*/, bool isComplex) {
        if (!largeDoc) {
            body += blockHtml;
            return;
        }
        // Suddivisione puramente content-defined sull'hash del NUOVO blocco (media ~80-96 blocchi/chunk,
        // ~100-120 chunk su 5.000 sezioni: minimizza il re-parse del CSS in insertHtml mantenendo ogni chunk ~1 ms):
        // se si inseriscono/modificano righe in testa, i tagli successivi si ri-sincronizzano da soli!
        const quint64 bh = fnv1a64(blockHtml);
        if (!curChunk.isEmpty() && (chunkBlocks >= 120 || (chunkBlocks >= 32 && (bh & 0x3F) == 0))) {
            flushChunk();
        }
        if (curChunk.isEmpty())
            chunkStartLine = startLine0;
        chunkEndLine = endLine0;
        curChunk += blockHtml;
        ++chunkBlocks;
        if (isComplex)
            chunkComplex = true;
    };

    int i = 0;
    while (i < n) {
        if ((i & 0x3F) == 0 && cancelled())
            return res;

        QString line = lines[i];
        if (line.endsWith('\r'))
            line.chop(1);
        const QString trimmed = line.trimmed();

        if (trimmed.isEmpty()) {
            ++i;
            continue;
        }

        const int blockStart = i;

        // 1) Blocco di codice recintato (```lang o ~~~lang)
        QChar fenceCh;
        int fenceLen = 0;
        QString codeLang;
        if (matchFenceStart(trimmed, fenceCh, fenceLen, codeLang)) {
            const QString closeMark(fenceLen, fenceCh);
            QStringList codeLines;
            ++i;
            while (i < n) {
                QString cl = lines[i];
                if (cl.endsWith('\r'))
                    cl.chop(1);
                if (cl.trimmed().startsWith(closeMark) && cl.trimmed().mid(fenceLen).trimmed().isEmpty()) {
                    ++i;
                    break;
                }
                codeLines << cl;
                ++i;
            }
            const QString highlighted = CodeLexer::highlightToHtml(codeLines.join('\n'), codeLang, p, profiles);
            appendBlock(blockStart, qMax(blockStart, i - 1),
                        QStringLiteral("<pre class=\"code\"><code>%1</code></pre>\n").arg(highlighted),
                        false, false);
            continue;
        }

        // 2) Titoli ATX (# .. ######) — niente <a name="..."> nel QTextDocument (evita O(N^2) in Qt6);
        //    la navigazione #slug usa m_headingSlugs -> O(log N) sui blocchi!
        if (trimmed.startsWith('#')) {
            int level = 0;
            while (level < trimmed.size() && level < 6 && trimmed.at(level) == '#')
                ++level;
            if (level > 0 && (level == trimmed.size() || trimmed.at(level).isSpace())) {
                QString headingText = trimmed.mid(level).trimmed();
                while (headingText.endsWith('#') && !headingText.endsWith(QLatin1String("\\#")))
                    headingText.chop(1);
                headingText = headingText.trimmed();
                const QString slug = slugifyHeading(headingText);
                if (!res.headingSlugs.contains(slug))
                    res.headingSlugs.insert(slug, blockStart);
                const QString hHtml = QStringLiteral("<h%1>%2</h%1>\n")
                                          .arg(level)
                                          .arg(renderInline(headingText, baseDir, allowedRootCanon, p, res));
                appendBlock(blockStart, blockStart, hHtml, true, false);
                ++i;
                continue;
            }
        }

        // 3) Linea orizzontale
        if (isHorizontalRule(trimmed)) {
            appendBlock(blockStart, blockStart, QStringLiteral("<hr />\n"), false, false);
            ++i;
            continue;
        }

        // 4) Citazione (> ...)
        if (trimmed.startsWith('>')) {
            QStringList qLines;
            while (i < n) {
                QString ql = lines[i];
                if (ql.endsWith('\r'))
                    ql.chop(1);
                const QString qt = ql.trimmed();
                if (!qt.startsWith('>'))
                    break;
                QString inner = qt.mid(1);
                if (inner.startsWith(' '))
                    inner = inner.mid(1);
                qLines << inner;
                ++i;
            }
            const MarkdownRenderResult sub =
                renderMarkdownImpl(qLines.join('\n'), baseDir, p, profiles, cancelFlag, allowedRootDir, false);
            const int bs = sub.html.indexOf(QLatin1String("<body>"));
            const int be = sub.html.lastIndexOf(QLatin1String("</body>"));
            const QString innerHtml =
                (bs >= 0 && be > bs) ? sub.html.mid(bs + 6, be - (bs + 6))
                                     : renderInline(qLines.join(' '), baseDir, allowedRootCanon, p, res);
            for (auto it = sub.localImages.constBegin(); it != sub.localImages.constEnd(); ++it)
                res.localImages.insert(it.key(), it.value());
            res.remoteImagesBlocked += sub.remoteImagesBlocked;
            appendBlock(blockStart, qMax(blockStart, i - 1),
                        QStringLiteral("<blockquote>%1</blockquote>\n").arg(innerHtml),
                        false, true);
            continue;
        }

        // 5) Tabella GFM
        QVector<QString> colAligns;
        if (i + 1 < n && trimmed.contains('|') && isTableSeparatorLine(lines[i + 1], colAligns)) {
            QString tbl;
            const QStringList headers = splitTableRow(line);
            tbl += QStringLiteral("<table><thead><tr>");
            for (int c = 0; c < headers.size(); ++c) {
                const QString al = (c < colAligns.size()) ? colAligns[c] : QStringLiteral("left");
                tbl += QStringLiteral("<th align=\"%1\">%2</th>")
                           .arg(al, renderInline(headers[c], baseDir, allowedRootCanon, p, res));
            }
            tbl += QStringLiteral("</tr></thead><tbody>\n");
            i += 2;
            while (i < n) {
                QString rl = lines[i];
                if (rl.endsWith('\r'))
                    rl.chop(1);
                if (rl.trimmed().isEmpty() || !rl.contains('|'))
                    break;
                const QStringList cells = splitTableRow(rl);
                tbl += QStringLiteral("<tr>");
                const int cols = qMax(headers.size(), cells.size());
                for (int c = 0; c < cols; ++c) {
                    const QString al = (c < colAligns.size()) ? colAligns[c] : QStringLiteral("left");
                    const QString txt = (c < cells.size()) ? cells[c] : QString();
                    tbl += QStringLiteral("<td align=\"%1\">%2</td>")
                               .arg(al, renderInline(txt, baseDir, allowedRootCanon, p, res));
                }
                tbl += QStringLiteral("</tr>\n");
                ++i;
            }
            tbl += QStringLiteral("</tbody></table>\n");
            appendBlock(blockStart, qMax(blockStart, i - 1), tbl, false, true);
            continue;
        }

        // 6) Elenchi puntati, numerati e attività (- [ ] / - [x]), inclusi livelli annidati
        int firstIndent = 0;
        QString firstBody;
        const bool isUl = matchUnorderedItem(line, firstIndent, firstBody);
        const bool isOl = !isUl && matchOrderedItem(line, firstIndent, firstBody);
        if (isUl || isOl) {
            QString listHtml;
            struct ListFrame {
                bool ordered;
                int indent;
                qsizetype openPos; // posizione di "<ul>" in listHtml, per togliere il pallino agli elenchi di attività
                bool taskStyled;
            };
            QVector<ListFrame> stack;
            auto openList = [&](bool ordered, int indent) {
                stack.push_back({ordered, indent, listHtml.size(), false});
                listHtml += ordered ? QStringLiteral("<ol>\n") : QStringLiteral("<ul>\n");
            };
            auto closeList = [&] {
                if (!stack.isEmpty()) {
                    listHtml += stack.back().ordered ? QStringLiteral("</ol>\n") : QStringLiteral("</ul>\n");
                    stack.pop_back();
                }
            };

            openList(isOl, firstIndent);
            while (i < n) {
                QString ll = lines[i];
                if (ll.endsWith('\r'))
                    ll.chop(1);
                int ind = 0;
                QString itemBody;
                const bool u = matchUnorderedItem(ll, ind, itemBody);
                const bool o = !u && matchOrderedItem(ll, ind, itemBody);
                if (!u && !o)
                    break;
                while (stack.size() > 1 && ind < stack.back().indent)
                    closeList();
                if (ind > stack.back().indent) {
                    openList(o, ind);
                } else if (o != stack.back().ordered) {
                    closeList();
                    openList(o, ind);
                }
                // Elenco attività GFM: [ ] / [x] / [X]
                QString prefix;
                if (!o && itemBody.size() >= 4 && itemBody.at(0) == '[' && itemBody.at(2) == ']' &&
                    itemBody.at(3) == ' ') {
                    const QChar mark = itemBody.at(1);
                    if (mark == ' ') {
                        prefix = QStringLiteral("<span style=\"color:%1;font-weight:600;\">☐ </span>")
                                     .arg(p.fgMuted.name());
                        itemBody = itemBody.mid(4);
                    } else if (mark == 'x' || mark == 'X') {
                        prefix = QStringLiteral("<span style=\"color:%1;font-weight:600;\">☑ </span>")
                                     .arg(p.successFg.name());
                        itemBody = itemBody.mid(4);
                    }
                    // Come su GitHub: negli elenchi di attività la casella sostituisce il pallino.
                    if (!prefix.isEmpty() && !stack.back().taskStyled) {
                        static const QString kTaskUl = QStringLiteral("<ul style=\"list-style-type:none;\">\n");
                        listHtml.replace(stack.back().openPos, 5, kTaskUl);
                        stack.back().taskStyled = true;
                    }
                }
                listHtml += QStringLiteral("<li>%1%2</li>\n")
                                .arg(prefix, renderInline(itemBody, baseDir, allowedRootCanon, p, res));
                ++i;
            }
            while (!stack.isEmpty())
                closeList();
            appendBlock(blockStart, qMax(blockStart, i - 1), listHtml, false, true);
            continue;
        }

        // 7) Paragrafo
        QStringList para;
        while (i < n) {
            QString pl = lines[i];
            if (pl.endsWith('\r'))
                pl.chop(1);
            const QString pt = pl.trimmed();
            if (pt.isEmpty())
                break;
            int tmpInd = 0;
            QString tmpBody;
            QChar tmpFc;
            int tmpFl = 0;
            QString tmpLang;
            QVector<QString> tmpAl;
            if (!para.isEmpty() &&
                (pt.startsWith('#') || pt.startsWith('>') || isHorizontalRule(pt) ||
                 matchFenceStart(pt, tmpFc, tmpFl, tmpLang) || matchUnorderedItem(pl, tmpInd, tmpBody) ||
                 matchOrderedItem(pl, tmpInd, tmpBody) ||
                 (i + 1 < n && pt.contains('|') && isTableSeparatorLine(lines[i + 1], tmpAl)))) {
                break;
            }
            para << pl;
            ++i;
        }
        QString joined;
        for (int k = 0; k < para.size(); ++k) {
            if (k > 0) {
                const bool hardBreak = para[k - 1].endsWith(QLatin1String("  "));
                joined += hardBreak ? QStringLiteral("<br />\n") : QStringLiteral(" ");
            }
            joined += renderInline(para[k].trimmed(), baseDir, allowedRootCanon, p, res);
        }
        appendBlock(blockStart, qMax(blockStart, i - 1), QStringLiteral("<p>%1</p>\n").arg(joined), false, false);
    }

    flushChunk();

    const QString css = QStringLiteral(
                            "body { background: %1; color: %2; font-family: sans-serif; font-size: 14px; line-height: 1.55; margin: 14px 18px; }"
                            "p, li, td, th { color: %2; font-family: sans-serif; font-size: 14px; line-height: 1.55; }"
                            "p { margin-top: 0; margin-bottom: 10px; }"
                            "h1, h2, h3, h4, h5, h6 { color: %2; font-family: sans-serif; margin-top: 16px; margin-bottom: 8px; }"
                            "h1 { font-size: 22px; border-bottom: 1px solid %3; padding-bottom: 4px; }"
                            "h2 { font-size: 18px; border-bottom: 1px solid %3; padding-bottom: 3px; }"
                            "h3 { font-size: 15px; }"
                            "a { color: %4; text-decoration: none; }"
                            "code { background: %5; color: %2; font-family: monospace; font-size: 13px; padding: 1px 4px; }"
                            "pre.code { background: %5; border: 1px solid %3; padding: 10px 12px; font-family: monospace; font-size: 13px; white-space: pre-wrap; }"
                            "pre.code code { background: transparent; padding: 0; }"
                            "blockquote { border-left: 3px solid %4; background: %6; color: %7; margin: 10px 0; padding: 6px 12px; }"
                            "table { border-collapse: collapse; margin: 10px 0; }"
                            "th, td { border: 1px solid %3; padding: 5px 10px; }"
                            "th { background: %5; font-weight: 600; }"
                            "hr { border: none; border-top: 1px solid %3; margin: 14px 0; }"
                            "ul, ol { margin-top: 4px; margin-bottom: 8px; }")
                            .arg(p.bg.name(), p.fg.name(), p.border.name(), p.accentText.name(), p.surfaceBg.name(),
                                 p.panelBg.name(), p.fgMuted.name());

    res.css = css;
    res.html = QStringLiteral("<!DOCTYPE html><html><head><meta charset=\"utf-8\"/><style>%1</style></head><body>%2</body></html>")
                   .arg(css, body);
    return res;
}

} // namespace

// ------------------------------------------------------------------ MarkdownRenderer

MarkdownRenderResult MarkdownRenderer::render(const QString &markdown,
                                              const QString &baseDir,
                                              const ThemePalette &p,
                                              const QVector<LanguageProfile> &profiles,
                                              const std::shared_ptr<std::atomic<bool>> &cancelFlag,
                                              const QString &allowedRootDir)
{
    return renderMarkdownImpl(markdown, baseDir, p, profiles, cancelFlag, allowedRootDir, true);
}

// ------------------------------------------------------------------ SafeMarkdownBrowser

SafeMarkdownBrowser::SafeMarkdownBrowser(QWidget *parent) : QTextBrowser(parent)
{
    setOpenLinks(false);
    setOpenExternalLinks(false);
    setReadOnly(true);
    setFrameShape(QFrame::NoFrame);
}

void SafeMarkdownBrowser::setAllowedLocalImages(const QHash<QString, QString> &map)
{
    m_localImages = map;
}

void SafeMarkdownBrowser::setStagingLocalImages(const QHash<QString, QString> &map)
{
    m_stagingLocalImages = map;
}

QVariant SafeMarkdownBrowser::loadResource(int type, const QUrl &name)
{
    if (type == QTextDocument::ImageResource) {
        const QString key = name.toString();
        QString path = m_localImages.value(key);
        if (path.isEmpty())
            path = m_stagingLocalImages.value(key);
        if (!path.isEmpty()) {
            QImage img(path);
            if (!img.isNull()) {
                const int maxW = qMax(240, viewport()->width() - 40);
                if (img.width() > maxW)
                    img = img.scaledToWidth(maxW, Qt::SmoothTransformation);
                return img;
            }
            return {};
        }
        ++m_blockedNetworkCount;
        return {};
    }
    ++m_blockedNetworkCount;
    return {};
}

namespace {
class SafeStagingDocument : public QTextDocument {
public:
    explicit SafeStagingDocument(SafeMarkdownBrowser *browser, QObject *parent = nullptr)
        : QTextDocument(parent), m_browser(browser)
    {
    }

protected:
    QVariant loadResource(int type, const QUrl &name) override
    {
        return m_browser ? m_browser->loadResource(type, name) : QVariant{};
    }

private:
    QPointer<SafeMarkdownBrowser> m_browser;
};
} // namespace

// ------------------------------------------------------------------ MarkdownPreviewPane

MarkdownPreviewPane::MarkdownPreviewPane(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("MarkdownPreviewPane"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_header = new QWidget;
    m_header->setObjectName(QStringLiteral("MarkdownHeader"));
    auto *hl = new QHBoxLayout(m_header);
    hl->setContentsMargins(10, 5, 10, 5);
    hl->setSpacing(8);

    m_titleLabel = new QLabel(tr("Anteprima Markdown"));
    hl->addWidget(m_titleLabel);
    hl->addStretch(1);
    m_statusLabel = new QLabel(tr("Pronto"));
    hl->addWidget(m_statusLabel);
    m_tabBtn = new QToolButton;
    m_tabBtn->setAutoRaise(true);
    m_tabBtn->setCheckable(true);
    m_tabBtn->setToolTip(tr("Apri l'anteprima come scheda a schermo intero"));
    m_tabBtn->setAccessibleName(tr("Anteprima Markdown come scheda"));
    Icons::bind(m_tabBtn, Icons::Id::TabView, Icons::Tone::Normal);
    connect(m_tabBtn, &QToolButton::toggled, this, &MarkdownPreviewPane::tabModeToggled);
    hl->addWidget(m_tabBtn);
    root->addWidget(m_header);

    m_browser = new SafeMarkdownBrowser;
    m_browser->setFont(markdownBaseFont());
    connect(m_browser, &QTextBrowser::anchorClicked, this, &MarkdownPreviewPane::onAnchorClicked);
    connect(m_browser->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int val) {
        if (m_syncingScroll || m_bgLayoutActive)
            return;
        const int maxV = m_browser->verticalScrollBar()->maximum();
        if (maxV > 0)
            emit scrolledToFraction(double(val) / double(maxV));
    });
    connect(m_browser->verticalScrollBar(), &QScrollBar::actionTriggered, this, [this](int) {
        if (!m_syncingScroll) {
            m_bgRestoreScroll = false;
            m_stagingRestoreScroll = false;
            m_savedRestoreValid = false;
            m_pendingScrollValid = false;
        }
    });
    root->addWidget(m_browser, 1);

    m_debounceTimer.setSingleShot(true);
    connect(&m_debounceTimer, &QTimer::timeout, this, &MarkdownPreviewPane::launchAsyncRender);
    connect(&m_renderWatcher, &QFutureWatcher<RenderJobOutput>::finished, this, [this] {
        RenderJobOutput out = m_renderWatcher.result();
        onRenderReady(out.gen, out.rev, std::move(out.result), out.startedAtMs);
    });

    m_externalUrlHandler = [](const QUrl &u) { QDesktopServices::openUrl(u); };

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &MarkdownPreviewPane::applyTheme);
    applyTheme();
}

MarkdownPreviewPane::~MarkdownPreviewPane()
{
    m_renderWatcher.disconnect(this);
    m_debounceTimer.stop();
    cancelStaging();
    stopBackgroundLayout();
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
}

bool MarkdownPreviewPane::hasPendingSource() const
{
    return !m_pendingMarkdown.isEmpty() || static_cast<bool>(m_sourceProvider);
}

void MarkdownPreviewPane::setSource(const QString &markdown,
                                    const QString &baseDir,
                                    quint64 revision,
                                    bool immediate,
                                    const QString &allowedRootDir)
{
    m_sourceProvider = {};
    m_pendingMarkdown = markdown;
    m_approxLines = markdown.count('\n') + 1;
    m_baseDir = baseDir;
    m_allowedRootDir = allowedRootDir;
    m_pendingRev = revision;
    if (isHidden()) {
        // Non sprecare CPU né bloccare la UI su un pannello nascosto: renderizza appena torna visibile.
        cancelPending();
        m_needsRenderOnShow = true;
        return;
    }
    m_needsRenderOnShow = false;
    scheduleRender(immediate);
}

void MarkdownPreviewPane::setDeferredSource(std::function<QString()> sourceProvider,
                                            int approxLineCount,
                                            const QString &baseDir,
                                            quint64 revision,
                                            bool immediate,
                                            const QString &allowedRootDir)
{
    m_pendingMarkdown.clear();
    m_sourceProvider = std::move(sourceProvider);
    m_approxLines = qMax(1, approxLineCount);
    m_baseDir = baseDir;
    m_allowedRootDir = allowedRootDir;
    m_pendingRev = revision;
    if (isHidden()) {
        cancelPending();
        m_needsRenderOnShow = true;
        return;
    }
    m_needsRenderOnShow = false;
    scheduleRender(immediate);
}

void MarkdownPreviewPane::cancelStaging()
{
    ++m_stagingGen;
    if (m_stagingDoc) {
        m_stagingDoc->deleteLater();
        m_stagingDoc = nullptr;
    }
    m_stagingResult = {};
    m_stagingChunks.clear();
    m_stagingChunkIdx = 0;
    m_stagingRestoreScroll = false;
    if (m_browser)
        m_browser->setStagingLocalImages({});
}

void MarkdownPreviewPane::stopBackgroundLayout()
{
    m_bgLayoutActive = false;
    m_bgRestoreScroll = false;
    ++m_bgLayoutGen;
}

void MarkdownPreviewPane::cancelPending()
{
    m_debounceTimer.stop();
    ++m_renderGen;
    cancelStaging();
    stopBackgroundLayout();
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
}

void MarkdownPreviewPane::clear()
{
    cancelPending();
    m_needsRenderOnShow = false;
    m_pendingMarkdown.clear();
    m_sourceProvider = {};
    m_approxLines = 0;
    m_baseDir.clear();
    m_lastHtml.clear();
    m_lastHtml.squeeze();
    m_renderedDocOwned = false;
    m_renderedCss.clear();
    m_renderedChunks.clear();
    m_renderedChunks.squeeze();
    m_headingSlugs.clear();
    m_totalSourceLines = 0;
    m_pendingScrollValid = false;
    m_savedRestoreValid = false;
    m_browser->setAllowedLocalImages({});
    m_browser->setStagingLocalImages({});
    m_browser->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    if (QTextDocument *cur = m_browser->document(); cur && cur->parent() == this) {
        auto *fresh = new QTextDocument(this);
        m_browser->setDocument(fresh);
        cur->deleteLater();
    } else {
        m_browser->clear();
    }
    m_statusLabel->setText(tr("Pronto"));
}

void MarkdownPreviewPane::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
    const bool hadPending = m_debounceTimer.isActive() || (m_stagingDoc != nullptr) || m_bgLayoutActive ||
                            (m_cancelFlag && !m_cancelFlag->load(std::memory_order_relaxed));
    cancelPending();
    if (hadPending && hasPendingSource())
        m_needsRenderOnShow = true;
}

void MarkdownPreviewPane::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    if (m_needsRenderOnShow && hasPendingSource()) {
        m_needsRenderOnShow = false;
        scheduleRender(true);
    }
}

void MarkdownPreviewPane::scheduleRender(bool immediate)
{
    if (immediate) {
        m_debounceTimer.stop();
        launchAsyncRender();
        return;
    }
    // Debounce adattivo O(1): 25 ms <= 1.500 righe, 45 ms > 1.500 righe (coalescing fluido durante
    // digitazione continua senza superare i 150 ms end-to-end su 5.000+ sezioni).
    m_debounceTimer.setInterval(m_approxLines > 1500 ? 45 : 25);
    m_debounceTimer.start();
}

void MarkdownPreviewPane::launchAsyncRender()
{
    const quint64 gen = ++m_renderGen;
    cancelStaging();
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_cancelFlag = cancel;

    const QString text = m_sourceProvider ? m_sourceProvider() : m_pendingMarkdown;
    const QString base = m_baseDir;
    const QString allowedRoot = m_allowedRootDir;
    const quint64 rev = m_pendingRev;
    const ThemePalette pal = ThemeManager::instance().palette();
    const auto profilesSnap = LanguageRegistry::instance().snapshotProfiles();
    const double startedAt = Clock::nowMs();

    m_renderWatcher.setFuture(QtConcurrent::run(
        markdownRenderPool(),
        [gen, rev, cancel, text, base, allowedRoot, pal, profilesSnap, startedAt]() -> RenderJobOutput {
            static const QVector<LanguageProfile> emptyProfiles;
            RenderJobOutput out;
            out.gen = gen;
            out.rev = rev;
            out.startedAtMs = startedAt;
            out.result = MarkdownRenderer::render(text, base, pal, profilesSnap ? *profilesSnap : emptyProfiles,
                                                  cancel, allowedRoot);
            return out;
        }));
}

bool MarkdownPreviewPane::tryPatchInPlace(quint64 revision, MarkdownRenderResult &res, double startedAtMs)
{
    QTextDocument *doc = m_browser ? m_browser->document() : nullptr;
    if (!m_renderedDocOwned || !doc || m_renderedCss != res.css)
        return false;
    if (m_renderedChunks.isEmpty() || res.chunks.size() <= 1)
        return false;

    const int oldTotalBlocks = doc->blockCount();
    const RenderedChunk &lastOld = m_renderedChunks.back();
    if (lastOld.firstBlock + lastOld.blockCount != oldTotalBlocks)
        return false;

    const int oldN = int(m_renderedChunks.size());
    const int newN = int(res.chunks.size());

    // Trova prefisso e suffisso identici per hash O(1)
    int prefix = 0;
    const int minN = qMin(oldN, newN);
    while (prefix < minN && m_renderedChunks[prefix].contentHash == res.chunks[prefix].contentHash)
        ++prefix;

    int suffix = 0;
    while (suffix < (minN - prefix) &&
           m_renderedChunks[oldN - 1 - suffix].contentHash == res.chunks[newN - 1 - suffix].contentHash) {
        ++suffix;
    }

    int oldStart = prefix;
    int oldEnd = oldN - suffix;
    int newStart = prefix;
    int newEnd = newN - suffix;

    // Caso 0: nessuna differenza HTML effettiva (es. spazi bianchi/righe vuote)
    if (oldStart == oldEnd && newStart == newEnd) {
        for (int k = 0; k < newN; ++k) {
            m_renderedChunks[k].startLine0 = res.chunks[k].startLine0;
            m_renderedChunks[k].endLine0 = res.chunks[k].endLine0;
        }
        m_lastHtml = std::move(res.html);
        m_headingSlugs = std::move(res.headingSlugs);
        m_totalSourceLines = res.totalSourceLines;
        m_lastRemoteBlocked = res.remoteImagesBlocked;
        m_displayedRev = revision;
        m_browser->setAllowedLocalImages(res.localImages);

        const double elapsed = Clock::nowMs() - startedAtMs;
        m_statusLabel->setText(tr("Aggiornato (%1 ms)").arg(int(std::lround(elapsed))));
        emit visiblePreviewUpdated(revision, elapsed);
        if (!m_bgLayoutActive) {
            emit previewUpdated(revision, elapsed);
        } else {
            m_bgLayoutRev = revision;
            m_bgLayoutStartedAtMs = startedAtMs;
        }
        return true;
    }

    const bool pureAppendAtEnd = (oldStart == oldN && oldEnd == oldN && newStart < newEnd);

    // Riduce inserimenti centrali o cancellazioni pure a una sostituzione >= 1 -> >= 1 includendo 1 chunk adiacente
    if (!pureAppendAtEnd) {
        if (oldStart == oldEnd) {
            if (oldEnd < oldN && newEnd < newN) {
                ++oldEnd;
                ++newEnd;
            } else if (oldStart > 0 && newStart > 0) {
                --oldStart;
                --newStart;
            } else {
                return false;
            }
        } else if (newStart == newEnd) {
            if (oldStart > 0 && newStart > 0) {
                --oldStart;
                --newStart;
            } else if (oldEnd < oldN && newEnd < newN) {
                ++oldEnd;
                ++newEnd;
            } else {
                return false;
            }
        }
    }

    const int oldChanged = oldEnd - oldStart;
    const int newChanged = newEnd - newStart;
    if (oldChanged > 8 || newChanged > 8)
        return false;
    if (!pureAppendAtEnd && oldStart == 0 && oldEnd == oldN)
        return false; // intero documento cambiato -> rebuild pulito

    // Per sicurezza assoluta sui frame interni Qt (table/list/blockquote), se la finestra modificata
    // o i suoi confini immediati toccano contenitori complessi lascia fare al rebuild incrementale (~150 ms).
    const int guardFrom = qMax(0, oldStart - 1);
    const int guardTo = qMin(oldN - 1, oldEnd);
    for (int k = guardFrom; k <= guardTo; ++k) {
        if (m_renderedChunks[k].hasComplexContainer)
            return false;
    }
    for (int k = newStart; k < newEnd; ++k) {
        if (res.chunks[k].hasComplexContainer)
            return false;
    }

    QScrollBar *sb = m_browser->verticalScrollBar();
    const int prevVal = sb->value();
    const int prevMax = sb->maximum();
    const bool wasAtBottom = (prevMax > 0 && prevVal >= prevMax - 6);

    m_syncingScroll = true;
    m_browser->setUpdatesEnabled(false);
    m_browser->setAllowedLocalImages(res.localImages);

    QVector<RenderedChunk> insertedChunks;
    insertedChunks.reserve(newChanged);

    if (pureAppendAtEnd) {
        QTextCursor cur(doc);
        cur.beginEditBlock();
        cur.movePosition(QTextCursor::End);
        for (int k = newStart; k < newEnd; ++k) {
            const int blkBefore = doc->blockCount();
            cur.insertBlock(QTextBlockFormat{}, QTextCharFormat{});
            cur.insertHtml(res.chunks[k].html);
            const int blkAfter = doc->blockCount();
            RenderedChunk rc;
            rc.startLine0 = res.chunks[k].startLine0;
            rc.endLine0 = res.chunks[k].endLine0;
            rc.contentHash = res.chunks[k].contentHash;
            rc.hasComplexContainer = res.chunks[k].hasComplexContainer;
            rc.firstBlock = blkBefore;
            rc.blockCount = qMax(1, blkAfter - blkBefore);
            insertedChunks.push_back(rc);
        }
        cur.endEditBlock();
    } else {
        const int startBlk = m_renderedChunks[oldStart].firstBlock;
        const int endBlk = m_renderedChunks[oldEnd - 1].firstBlock + m_renderedChunks[oldEnd - 1].blockCount - 1;
        const QTextBlock fb = doc->findBlockByNumber(startBlk);
        const QTextBlock lb = doc->findBlockByNumber(endBlk);
        if (!fb.isValid() || !lb.isValid()) {
            m_browser->setUpdatesEnabled(true);
            m_syncingScroll = false;
            return false;
        }

        QTextCursor cur(doc);
        cur.beginEditBlock();
        cur.setPosition(fb.position());
        cur.setPosition(lb.position() + lb.length() - 1, QTextCursor::KeepAnchor);
        cur.removeSelectedText();
        cur.setBlockFormat(QTextBlockFormat{});
        cur.setCharFormat(QTextCharFormat{});

        int runningBlk = startBlk;
        for (int k = newStart; k < newEnd; ++k) {
            const int blkBefore = doc->blockCount();
            int addedCount = 0;
            if (k == newStart) {
                cur.insertHtml(res.chunks[k].html);
                addedCount = (doc->blockCount() - blkBefore) + 1;
            } else {
                cur.insertBlock(QTextBlockFormat{}, QTextCharFormat{});
                cur.insertHtml(res.chunks[k].html);
                addedCount = doc->blockCount() - blkBefore;
            }
            RenderedChunk rc;
            rc.startLine0 = res.chunks[k].startLine0;
            rc.endLine0 = res.chunks[k].endLine0;
            rc.contentHash = res.chunks[k].contentHash;
            rc.hasComplexContainer = res.chunks[k].hasComplexContainer;
            rc.firstBlock = runningBlk;
            rc.blockCount = qMax(1, addedCount);
            runningBlk += rc.blockCount;
            insertedChunks.push_back(rc);
        }
        cur.endEditBlock();
    }

    const int newTotalBlocks = doc->blockCount();
    const int deltaBlocks = newTotalBlocks - oldTotalBlocks;

    QVector<RenderedChunk> updated;
    updated.reserve(newN);
    for (int k = 0; k < oldStart; ++k) {
        RenderedChunk rc = m_renderedChunks[k];
        rc.startLine0 = res.chunks[k].startLine0;
        rc.endLine0 = res.chunks[k].endLine0;
        updated.push_back(rc);
    }
    for (const RenderedChunk &rc : insertedChunks)
        updated.push_back(rc);
    for (int k = oldEnd; k < oldN; ++k) {
        const int newIdx = newEnd + (k - oldEnd);
        RenderedChunk rc = m_renderedChunks[k];
        rc.startLine0 = res.chunks[newIdx].startLine0;
        rc.endLine0 = res.chunks[newIdx].endLine0;
        rc.firstBlock += deltaBlocks;
        updated.push_back(rc);
    }

    // Verifica invariante esatta dei blocchi: se mai violata, lascia al rebuild completo.
    if (updated.isEmpty() || updated.back().firstBlock + updated.back().blockCount != newTotalBlocks) {
        m_browser->setUpdatesEnabled(true);
        m_syncingScroll = false;
        return false;
    }

    m_renderedChunks = std::move(updated);
    m_lastHtml = std::move(res.html);
    m_headingSlugs = std::move(res.headingSlugs);
    m_totalSourceLines = res.totalSourceLines;
    m_lastRemoteBlocked = res.remoteImagesBlocked;
    m_displayedRev = revision;

    if (wasAtBottom) {
        if (doc->blockCount() > 0) {
            (void)doc->documentLayout()->blockBoundingRect(doc->lastBlock());
            flushDocumentScrollRange(doc);
        }
        sb->setValue(sb->maximum());
    } else if (prevVal > 0) {
        sb->setValue(qBound(0, prevVal, sb->maximum()));
    }
    m_browser->setUpdatesEnabled(true);
    m_syncingScroll = false;

    const double elapsed = Clock::nowMs() - startedAtMs;
    m_statusLabel->setText(tr("Aggiornato (%1 ms)").arg(int(std::lround(elapsed))));
    emit visiblePreviewUpdated(revision, elapsed);
    if (!m_bgLayoutActive) {
        emit previewUpdated(revision, elapsed);
    } else {
        m_bgLayoutBlockIdx = qMax(0, qMin(m_bgLayoutBlockIdx + deltaBlocks, newTotalBlocks));
        m_bgLayoutRev = revision;
        m_bgLayoutStartedAtMs = startedAtMs;
    }
    return true;
}

void MarkdownPreviewPane::onRenderReady(quint64 gen, quint64 revision, MarkdownRenderResult res, double startedAtMs)
{
    if (gen != m_renderGen)
        return;
    if (isHidden()) {
        m_needsRenderOnShow = hasPendingSource();
        return;
    }

    // Documenti ordinari (<= 600 righe): percorso diretto a zero overhead (~10-20 ms su 500 righe).
    if (res.chunks.size() <= 1) {
        cancelStaging();
        stopBackgroundLayout();
        m_renderedDocOwned = false;
        m_renderedCss = res.css;
        m_renderedChunks.clear();
        m_pendingScrollValid = false;
        m_savedRestoreValid = false;
        m_browser->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        m_lastHtml = res.html;
        m_headingSlugs = std::move(res.headingSlugs);
        m_totalSourceLines = res.totalSourceLines;
        m_lastRemoteBlocked = res.remoteImagesBlocked;
        m_displayedRev = revision;

        QScrollBar *sb = m_browser->verticalScrollBar();
        const int prevVal = sb->value();
        const int prevMax = sb->maximum();
        const double prevRatio = (prevMax > 0) ? double(prevVal) / double(prevMax) : 0.0;

        m_syncingScroll = true;
        m_browser->setUpdatesEnabled(false);
        m_browser->setAllowedLocalImages(res.localImages);
        m_browser->setHtml(res.html);
        const int newMax = sb->maximum();
        if (prevVal > 0 && newMax > 0)
            sb->setValue(qBound(0, int(std::lround(prevRatio * newMax)), newMax));
        m_browser->setUpdatesEnabled(true);
        m_syncingScroll = false;

        const double elapsed = Clock::nowMs() - startedAtMs;
        m_statusLabel->setText(tr("Aggiornato (%1 ms)").arg(int(std::lround(elapsed))));
        emit visiblePreviewUpdated(revision, elapsed);
        emit previewUpdated(revision, elapsed);
        return;
    }

    // Documenti grandi (> 600 righe): tenta prima il diff-patch in-place dei soli chunk modificati (< 8 ms)!
    if (tryPatchInPlace(revision, res, startedAtMs))
        return;

    // Altrimenti (apertura iniziale, cambio tema o modifica massiva > 8 chunk):
    // fase 1 costruisce SafeStagingDocument a fette <= 3,5 ms, poi fase 2 completa il layout.
    // Preserva l'eventuale posizione di lettura già salvata (es. cambio tema o rebuild interrotto).
    bool restoreScroll = false;
    bool restoreAtBottom = false;
    double restoreRatio = 0.0;
    if (m_savedRestoreValid) {
        restoreScroll = true;
        restoreAtBottom = m_savedRestoreAtBottom;
        restoreRatio = m_savedRestoreRatio;
        m_savedRestoreValid = false;
    } else if (m_stagingRestoreScroll) {
        restoreScroll = true;
        restoreAtBottom = m_stagingRestoreAtBottom;
        restoreRatio = m_stagingRestoreRatio;
    } else if (m_bgRestoreScroll) {
        restoreScroll = true;
        restoreAtBottom = m_bgRestoreAtBottom;
        restoreRatio = m_bgRestoreRatio;
    } else {
        QScrollBar *sb = m_browser->verticalScrollBar();
        const int prevVal = sb->value();
        const int prevMax = sb->maximum();
        restoreScroll = (prevVal > 0 && prevMax > 0);
        restoreAtBottom = (prevMax > 0 && prevVal >= prevMax - 8);
        restoreRatio = (prevMax > 0) ? double(prevVal) / double(prevMax) : 0.0;
    }

    cancelStaging();
    stopBackgroundLayout();

    m_stagingRestoreScroll = restoreScroll;
    m_stagingRestoreAtBottom = restoreAtBottom;
    m_stagingRestoreRatio = restoreRatio;

    m_stagingGen = gen;
    m_stagingRev = revision;
    m_stagingStartedAtMs = startedAtMs;
    m_stagingResult = std::move(res);
    m_stagingChunks.clear();
    m_stagingChunks.reserve(m_stagingResult.chunks.size());
    m_stagingChunkIdx = 0;

    // Su documenti > 600 righe la barra verticale è sempre necessaria: fissarla prima dello staging
    // impedisce a setDocument() di restringere il viewport e scatenare un re-layout sincrono.
    m_browser->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    m_browser->setStagingLocalImages(m_stagingResult.localImages);
    auto *doc = new SafeStagingDocument(m_browser, this);
    doc->setUndoRedoEnabled(false);
    doc->setDefaultFont(m_browser->font());
    doc->setDefaultStyleSheet(m_stagingResult.css);
    doc->setDocumentMargin(14);
    m_stagingDoc = doc;

    QTimer::singleShot(0, this, &MarkdownPreviewPane::pumpStagingChunks);
}

void MarkdownPreviewPane::pumpStagingChunks()
{
    if (!m_stagingDoc || m_stagingGen != m_renderGen || isHidden()) {
        const bool wasHidden = isHidden();
        cancelStaging();
        if (wasHidden && hasPendingSource())
            m_needsRenderOnShow = true;
        return;
    }

    const double sliceStart = Clock::nowMs();
    const int totalChunks = int(m_stagingResult.chunks.size());

    QTextCursor cur(m_stagingDoc);
    cur.movePosition(QTextCursor::End);

    while (m_stagingChunkIdx < totalChunks) {
        const MarkdownChunk &ch = m_stagingResult.chunks.at(m_stagingChunkIdx);
        const int blkBefore = m_stagingDoc->blockCount();
        int firstBlk = 0;
        int blkCount = 0;
        if (m_stagingChunkIdx == 0) {
            cur.insertHtml(ch.html);
            firstBlk = 0;
            blkCount = qMax(1, m_stagingDoc->blockCount());
        } else {
            cur.insertBlock(QTextBlockFormat{}, QTextCharFormat{});
            cur.insertHtml(ch.html);
            firstBlk = blkBefore;
            blkCount = qMax(1, m_stagingDoc->blockCount() - blkBefore);
        }
        RenderedChunk rc;
        rc.startLine0 = ch.startLine0;
        rc.endLine0 = ch.endLine0;
        rc.contentHash = ch.contentHash;
        rc.hasComplexContainer = ch.hasComplexContainer;
        rc.firstBlock = firstBlk;
        rc.blockCount = blkCount;
        m_stagingChunks.push_back(rc);
        ++m_stagingChunkIdx;
        if (Clock::nowMs() - sliceStart >= kGuiSliceBudgetMs)
            break;
    }

    if (m_stagingChunkIdx < totalChunks) {
        QTimer::singleShot(0, this, &MarkdownPreviewPane::pumpStagingChunks);
        return;
    }

    commitStagingDocument();
}

void MarkdownPreviewPane::commitStagingDocument()
{
    QTextDocument *readyDoc = m_stagingDoc;
    m_stagingDoc = nullptr;
    MarkdownRenderResult done = std::move(m_stagingResult);
    m_stagingResult = {};
    QVector<RenderedChunk> readyChunks = std::move(m_stagingChunks);
    m_stagingChunks.clear();
    const quint64 rev = m_stagingRev;
    const double startedAt = m_stagingStartedAtMs;
    const bool restoreScroll = m_stagingRestoreScroll;
    const bool restoreBottom = m_stagingRestoreAtBottom;
    const double restoreRatio = m_stagingRestoreRatio;

    m_lastHtml = std::move(done.html);
    m_renderedCss = std::move(done.css);
    m_renderedChunks = std::move(readyChunks);
    m_renderedDocOwned = true;
    m_headingSlugs = std::move(done.headingSlugs);
    m_totalSourceLines = done.totalSourceLines;
    m_lastRemoteBlocked = done.remoteImagesBlocked;
    m_displayedRev = rev;

    m_syncingScroll = true;
    m_browser->setUpdatesEnabled(false);
    m_browser->setAllowedLocalImages(done.localImages);
    m_browser->setStagingLocalImages({});
    QPointer<QTextDocument> oldDoc(m_browser->document());
    m_browser->setDocument(readyDoc);
    if (oldDoc && oldDoc != readyDoc && oldDoc->parent() == this)
        oldDoc->deleteLater();
    m_browser->setUpdatesEnabled(true);
    m_syncingScroll = false;

    const double visElapsed = Clock::nowMs() - startedAt;
    m_statusLabel->setText(tr("Aggiornato (%1 ms)").arg(int(std::lround(visElapsed))));
    emit visiblePreviewUpdated(rev, visElapsed);

    // Fase 2: completa il layout sul documento live a fette <= 3,5 ms (zero blocchi UI)
    // e ripristina la posizione di lettura precedente senza salti appena il layout è completo.
    const int totalBlks = readyDoc->blockCount();
    if (totalBlks <= 1) {
        m_bgLayoutActive = false;
        emit previewUpdated(rev, visElapsed);
        return;
    }

    m_bgLayoutActive = true;
    ++m_bgLayoutGen;
    m_bgLayoutRev = rev;
    m_bgLayoutStartedAtMs = startedAt;
    m_bgLayoutBlockIdx = 0;
    m_bgRestoreScroll = restoreScroll;
    m_bgRestoreAtBottom = restoreBottom;
    m_bgRestoreRatio = restoreRatio;
    const quint64 layoutGen = m_bgLayoutGen;
    QTimer::singleShot(0, this, [this, layoutGen] {
        if (m_bgLayoutActive && m_bgLayoutGen == layoutGen)
            pumpBackgroundLayout();
    });
}

void MarkdownPreviewPane::pumpBackgroundLayout()
{
    if (!m_bgLayoutActive || isHidden() || !m_renderedDocOwned || !m_browser || !m_browser->document()) {
        m_bgLayoutActive = false;
        return;
    }
    QTextDocument *doc = m_browser->document();
    const int totalBlks = doc->blockCount();
    QAbstractTextDocumentLayout *lay = doc->documentLayout();
    const double sliceStart = Clock::nowMs();
    constexpr int kStepBlocks = 40;

    while (m_bgLayoutBlockIdx < totalBlks) {
        m_bgLayoutBlockIdx = qMin(m_bgLayoutBlockIdx + kStepBlocks, totalBlks);
        const QTextBlock blk = doc->findBlockByNumber(qMin(m_bgLayoutBlockIdx, totalBlks - 1));
        if (blk.isValid())
            (void)lay->blockBoundingRect(blk);
        if (Clock::nowMs() - sliceStart >= kGuiSliceBudgetMs)
            break;
    }

    if (m_bgLayoutBlockIdx < totalBlks) {
        const quint64 layoutGen = m_bgLayoutGen;
        QTimer::singleShot(0, this, [this, layoutGen] {
            if (m_bgLayoutActive && m_bgLayoutGen == layoutGen)
                pumpBackgroundLayout();
        });
        return;
    }

    m_bgLayoutActive = false;
    // Tutti i blocchi sono già impaginati: notifica subito QTextBrowser così sb->maximum()
    // è aggiornato in modo sincrono senza attendere il timer differito interno di Qt.
    m_syncingScroll = true;
    flushDocumentScrollRange(doc);
    m_syncingScroll = false;
    if (m_pendingScrollValid) {
        const int line0 = m_pendingScrollLine0;
        const int totalLines = m_pendingScrollTotalLines;
        const bool atBottom = m_pendingScrollAtBottom;
        m_pendingScrollValid = false;
        m_bgRestoreScroll = false;
        scrollToSourceLine(line0, totalLines, atBottom);
    } else if (m_bgRestoreScroll) {
        m_bgRestoreScroll = false;
        QScrollBar *sb = m_browser->verticalScrollBar();
        const int newMax = sb->maximum();
        if (newMax > 0) {
            m_syncingScroll = true;
            if (m_bgRestoreAtBottom)
                sb->setValue(newMax);
            else
                sb->setValue(qBound(0, int(std::lround(m_bgRestoreRatio * newMax)), newMax));
            m_syncingScroll = false;
        }
    }
    const double totalElapsed = Clock::nowMs() - m_bgLayoutStartedAtMs;
    m_statusLabel->setText(tr("Aggiornato (%1 ms)").arg(int(std::lround(totalElapsed))));
    emit previewUpdated(m_bgLayoutRev, totalElapsed);
}

void MarkdownPreviewPane::scrollToSourceLine(int line0, int totalLines, bool atBottom)
{
    QScrollBar *sb = m_browser->verticalScrollBar();
    QTextDocument *doc = m_browser->document();
    if (!doc)
        return;

    m_bgRestoreScroll = false;
    m_syncingScroll = true;
    if (atBottom || (totalLines > 1 && line0 >= totalLines - 1)) {
        if (doc->blockCount() > 0) {
            (void)doc->documentLayout()->blockBoundingRect(doc->lastBlock());
            flushDocumentScrollRange(doc);
            if (m_bgLayoutActive)
                m_bgLayoutBlockIdx = doc->blockCount();
        }
        sb->setValue(sb->maximum());
        m_syncingScroll = false;
        return;
    }
    if (line0 <= 0) {
        sb->setValue(0);
        m_syncingScroll = false;
        return;
    }

    if (!m_renderedChunks.isEmpty()) {
        auto it = std::upper_bound(m_renderedChunks.constBegin(), m_renderedChunks.constEnd(), line0,
                                   [](int l, const RenderedChunk &c) { return l < c.startLine0; });
        if (it != m_renderedChunks.constBegin())
            --it;
        const RenderedChunk &rc = *it;
        const int span = qMax(1, rc.endLine0 - rc.startLine0 + 1);
        const double sub = qBound(0.0, double(line0 - rc.startLine0) / double(span), 1.0);
        const int targetBlk = qBound(rc.firstBlock,
                                     rc.firstBlock + int(std::floor(sub * rc.blockCount)),
                                     rc.firstBlock + qMax(0, rc.blockCount - 1));
        const QTextBlock blk = doc->findBlockByNumber(targetBlk);
        if (blk.isValid()) {
            const QRectF br = doc->documentLayout()->blockBoundingRect(blk);
            if (m_bgLayoutActive)
                m_bgLayoutBlockIdx = qMax(m_bgLayoutBlockIdx, targetBlk);
            const int targetY = int(std::lround(br.top()));
            int maxV = sb->maximum();
            if (maxV < targetY) {
                flushDocumentScrollRange(doc);
                if (m_bgLayoutActive)
                    m_bgLayoutBlockIdx = doc->blockCount();
                maxV = sb->maximum();
            }
            if (maxV > 0) {
                sb->setValue(qBound(0, targetY, maxV));
                m_syncingScroll = false;
                return;
            }
        }
    }

    const int maxV = sb->maximum();
    if (maxV > 0) {
        const double frac = qBound(0.0, double(line0) / double(qMax(1, totalLines - 1)), 1.0);
        sb->setValue(int(std::lround(frac * maxV)));
    }
    m_syncingScroll = false;
}

void MarkdownPreviewPane::syncFromEditorScroll(int firstVisibleLine0, int totalLines, bool atBottom)
{
    if (m_syncingScroll || !isVisible() || totalLines <= 1)
        return;
    if (m_stagingDoc || (m_renderedChunks.isEmpty() && (m_debounceTimer.isActive() || m_renderWatcher.isRunning()))) {
        m_pendingScrollValid = true;
        m_pendingScrollLine0 = firstVisibleLine0;
        m_pendingScrollTotalLines = totalLines;
        m_pendingScrollAtBottom = atBottom;
    } else {
        m_pendingScrollValid = false;
    }
    scrollToSourceLine(firstVisibleLine0, totalLines, atBottom);
}

void MarkdownPreviewPane::onAnchorClicked(const QUrl &url)
{
    const QString raw = url.toString().trimmed();
    if (raw.isEmpty())
        return;

    // 1) Ancora interna (#sezione): navigazione O(log N) via indice titoli
    if (raw.startsWith('#')) {
        const QString slug = raw.mid(1);
        const int targetLine = m_headingSlugs.value(slug, -1);
        if (targetLine >= 0)
            scrollToSourceLine(targetLine, qMax(1, m_totalSourceLines), false);
        else
            m_browser->scrollToAnchor(slug);
        return;
    }

    // 2) Link http(s): apre nel browser SOLO al clic esplicito
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
        if (m_externalUrlHandler)
            m_externalUrlHandler(url);
        return;
    }

    // 3) Qualsiasi altro schema esplicito (javascript:, file:, mailto:, data:, ftp:, ecc.): BLOCCATO!
    if (!scheme.isEmpty()) {
        emit blockedLinkClicked(raw);
        return;
    }

    // 4) Link a file locale relativo: apre in Lesto senza MAI eseguirlo!
    QString relPath = url.path();
    if (relPath.isEmpty())
        relPath = raw;
    const QString candidate =
        QFileInfo(relPath).isAbsolute() ? relPath : (!m_baseDir.isEmpty() ? QDir(m_baseDir).filePath(relPath) : QString());
    if (!candidate.isEmpty() && QFileInfo(candidate).isFile()) {
        emit localFileLinkClicked(QFileInfo(candidate).canonicalFilePath());
    } else {
        emit blockedLinkClicked(raw);
    }
}

void MarkdownPreviewPane::setTabMode(bool asTab)
{
    if (!m_tabBtn)
        return;
    QSignalBlocker b(m_tabBtn);
    m_tabBtn->setChecked(asTab);
    m_tabBtn->setToolTip(asTab ? tr("Riaggancia l'anteprima affiancata al codice")
                               : tr("Apri l'anteprima come scheda a schermo intero"));
}

void MarkdownPreviewPane::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    const QString themeKey = QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
                                 .arg(p.bg.name(), p.fg.name(), p.border.name(), p.accentText.name(),
                                      p.surfaceBg.name(), p.panelBg.name(), p.fgMuted.name());
    if (themeKey == m_appliedThemeKey)
        return;

    // Salva la posizione di lettura prima che setStyleSheet possa alterare la geometria della barra.
    if (m_browser && !m_savedRestoreValid) {
        if (m_stagingRestoreScroll) {
            m_savedRestoreValid = true;
            m_savedRestoreAtBottom = m_stagingRestoreAtBottom;
            m_savedRestoreRatio = m_stagingRestoreRatio;
        } else if (m_bgRestoreScroll) {
            m_savedRestoreValid = true;
            m_savedRestoreAtBottom = m_bgRestoreAtBottom;
            m_savedRestoreRatio = m_bgRestoreRatio;
        } else {
            QScrollBar *sb = m_browser->verticalScrollBar();
            if (sb && sb->maximum() > 0 && sb->value() > 0) {
                m_savedRestoreValid = true;
                m_savedRestoreAtBottom = (sb->value() >= sb->maximum() - 8);
                m_savedRestoreRatio = double(sb->value()) / double(sb->maximum());
            }
        }
    }

    m_appliedThemeKey = themeKey;
    m_header->setStyleSheet(QStringLiteral(
                                "QWidget#MarkdownHeader { background: %1; border-bottom: 1px solid %2; }"
                                "QWidget#MarkdownHeader QLabel { color: %3; font-size: 12px; }")
                                .arg(p.panelBg.name(), p.border.name(), p.fg.name()));
    m_statusLabel->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 11px; }").arg(p.fgMuted.name()));
    m_browser->setStyleSheet(QStringLiteral("QTextBrowser { background: %1; color: %2; border: none; }")
                                 .arg(p.bg.name(), p.fg.name()));
    if (isVisible() && hasPendingSource())
        scheduleRender(true);
}
