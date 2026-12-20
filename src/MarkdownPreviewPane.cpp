#include "MarkdownPreviewPane.h"

#include "Clock.h"
#include "CodeLexer.h"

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
#include <QThreadPool>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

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
                        if (!abs.isEmpty() && QFileInfo(abs).isFile()) {
                            const QString key = QStringLiteral("localimg:%1").arg(res.localImages.size());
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
                               .arg(htmlEscape(href), renderInline(label, baseDir, pal, res));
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
                           .arg(renderInline(raw.mid(i + 2, end - (i + 2)), baseDir, pal, res));
                i = end + 2;
                continue;
            }
        }

        // Barrato ~~...~~
        if (ch == '~' && i + 1 < n && raw.at(i + 1) == '~') {
            const int end = raw.indexOf(QLatin1String("~~"), i + 2);
            if (end > i + 2) {
                out += QStringLiteral("<s>%1</s>")
                           .arg(renderInline(raw.mid(i + 2, end - (i + 2)), baseDir, pal, res));
                i = end + 2;
                continue;
            }
        }

        // Corsivo *...* o _..._
        if (ch == '*' || (ch == '_' && (i == 0 || !raw.at(i - 1).isLetterOrNumber()))) {
            const int end = raw.indexOf(ch, i + 1);
            if (end > i + 1 && (ch == '*' || end + 1 >= n || !raw.at(end + 1).isLetterOrNumber())) {
                out += QStringLiteral("<em>%1</em>")
                           .arg(renderInline(raw.mid(i + 1, end - (i + 1)), baseDir, pal, res));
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

} // namespace

// ------------------------------------------------------------------ MarkdownRenderer

MarkdownRenderResult MarkdownRenderer::render(const QString &markdown,
                                              const QString &baseDir,
                                              const ThemePalette &p,
                                              const QVector<LanguageProfile> &profiles,
                                              const std::shared_ptr<std::atomic<bool>> &cancelFlag)
{
    MarkdownRenderResult res;
    auto cancelled = [&]() -> bool { return cancelFlag && cancelFlag->load(std::memory_order_relaxed); };

    const QStringList lines = markdown.split('\n');
    const int n = lines.size();

    QString body;
    body.reserve(markdown.size() * 2 + 512);

    auto addAnchor = [&](int line0) {
        res.anchoredLines.push_back(line0);
        body += QStringLiteral("<a name=\"l-%1\"></a>").arg(line0);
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

        // 1) Blocco di codice recintato (```lang o ~~~lang)
        QChar fenceCh;
        int fenceLen = 0;
        QString codeLang;
        if (matchFenceStart(trimmed, fenceCh, fenceLen, codeLang)) {
            addAnchor(i);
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
            body += QStringLiteral("<pre class=\"code\"><code>%1</code></pre>\n").arg(highlighted);
            continue;
        }

        // 2) Titoli ATX (# .. ######)
        if (trimmed.startsWith('#')) {
            int level = 0;
            while (level < trimmed.size() && level < 6 && trimmed.at(level) == '#')
                ++level;
            if (level > 0 && (level == trimmed.size() || trimmed.at(level).isSpace())) {
                addAnchor(i);
                QString headingText = trimmed.mid(level).trimmed();
                while (headingText.endsWith('#') && !headingText.endsWith(QLatin1String("\\#")))
                    headingText.chop(1);
                headingText = headingText.trimmed();
                const QString slug = slugifyHeading(headingText);
                body += QStringLiteral("<h%1><a name=\"%2\"></a>%3</h%1>\n")
                            .arg(level)
                            .arg(htmlEscape(slug), renderInline(headingText, baseDir, p, res));
                ++i;
                continue;
            }
        }

        // 3) Linea orizzontale
        if (isHorizontalRule(trimmed)) {
            addAnchor(i);
            body += QStringLiteral("<hr />\n");
            ++i;
            continue;
        }

        // 4) Citazione (> ...)
        if (trimmed.startsWith('>')) {
            addAnchor(i);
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
            // Renderizza il contenuto della citazione (supporta anche citazioni annidate)
            const MarkdownRenderResult sub = render(qLines.join('\n'), baseDir, p, profiles, cancelFlag);
            // Estrae solo il contenuto interno di <body>...</body>
            const int bs = sub.html.indexOf(QLatin1String("<body>"));
            const int be = sub.html.lastIndexOf(QLatin1String("</body>"));
            const QString innerHtml =
                (bs >= 0 && be > bs) ? sub.html.mid(bs + 6, be - (bs + 6)) : renderInline(qLines.join(' '), baseDir, p, res);
            for (auto it = sub.localImages.constBegin(); it != sub.localImages.constEnd(); ++it)
                res.localImages.insert(it.key(), it.value());
            res.remoteImagesBlocked += sub.remoteImagesBlocked;
            body += QStringLiteral("<blockquote>%1</blockquote>\n").arg(innerHtml);
            continue;
        }

        // 5) Tabella GFM
        QVector<QString> colAligns;
        if (i + 1 < n && trimmed.contains('|') && isTableSeparatorLine(lines[i + 1], colAligns)) {
            addAnchor(i);
            const QStringList headers = splitTableRow(line);
            body += QStringLiteral("<table><thead><tr>");
            for (int c = 0; c < headers.size(); ++c) {
                const QString al = (c < colAligns.size()) ? colAligns[c] : QStringLiteral("left");
                body += QStringLiteral("<th align=\"%1\">%2</th>")
                            .arg(al, renderInline(headers[c], baseDir, p, res));
            }
            body += QStringLiteral("</tr></thead><tbody>\n");
            i += 2;
            while (i < n) {
                QString rl = lines[i];
                if (rl.endsWith('\r'))
                    rl.chop(1);
                if (rl.trimmed().isEmpty() || !rl.contains('|'))
                    break;
                const QStringList cells = splitTableRow(rl);
                body += QStringLiteral("<tr>");
                const int cols = qMax(headers.size(), cells.size());
                for (int c = 0; c < cols; ++c) {
                    const QString al = (c < colAligns.size()) ? colAligns[c] : QStringLiteral("left");
                    const QString txt = (c < cells.size()) ? cells[c] : QString();
                    body += QStringLiteral("<td align=\"%1\">%2</td>")
                                .arg(al, renderInline(txt, baseDir, p, res));
                }
                body += QStringLiteral("</tr>\n");
                ++i;
            }
            body += QStringLiteral("</tbody></table>\n");
            continue;
        }

        // 6) Elenchi puntati, numerati e attività (- [ ] / - [x]), inclusi livelli annidati
        int firstIndent = 0;
        QString firstBody;
        const bool isUl = matchUnorderedItem(line, firstIndent, firstBody);
        const bool isOl = !isUl && matchOrderedItem(line, firstIndent, firstBody);
        if (isUl || isOl) {
            addAnchor(i);
            struct ListFrame {
                bool ordered;
                int indent;
            };
            QVector<ListFrame> stack;
            auto openList = [&](bool ordered, int indent) {
                stack.push_back({ordered, indent});
                body += ordered ? QStringLiteral("<ol>\n") : QStringLiteral("<ul>\n");
            };
            auto closeList = [&] {
                if (!stack.isEmpty()) {
                    body += stack.back().ordered ? QStringLiteral("</ol>\n") : QStringLiteral("</ul>\n");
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
                }
                body += QStringLiteral("<li>%1%2</li>\n").arg(prefix, renderInline(itemBody, baseDir, p, res));
                ++i;
            }
            while (!stack.isEmpty())
                closeList();
            continue;
        }

        // 7) Paragrafo
        addAnchor(i);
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
            joined += renderInline(para[k].trimmed(), baseDir, p, res);
        }
        body += QStringLiteral("<p>%1</p>\n").arg(joined);
    }

    const QString css = QStringLiteral(
                            "body { background: %1; color: %2; font-family: sans-serif; font-size: 14px; line-height: 1.55; margin: 14px 18px; }"
                            "h1, h2, h3, h4, h5, h6 { color: %2; margin-top: 16px; margin-bottom: 8px; }"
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

    res.html = QStringLiteral("<!DOCTYPE html><html><head><meta charset=\"utf-8\"/><style>%1</style></head><body>%2</body></html>")
                   .arg(css, body);
    return res;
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

QVariant SafeMarkdownBrowser::loadResource(int type, const QUrl &name)
{
    if (type == QTextDocument::ImageResource) {
        const QString key = name.toString();
        const auto it = m_localImages.constFind(key);
        if (it != m_localImages.constEnd()) {
            QImage img(it.value());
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
    root->addWidget(m_header);

    m_browser = new SafeMarkdownBrowser;
    connect(m_browser, &QTextBrowser::anchorClicked, this, &MarkdownPreviewPane::onAnchorClicked);
    connect(m_browser->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int val) {
        if (m_syncingScroll)
            return;
        const int maxV = m_browser->verticalScrollBar()->maximum();
        if (maxV > 0)
            emit scrolledToFraction(double(val) / double(maxV));
    });
    root->addWidget(m_browser, 1);

    m_debounceTimer.setSingleShot(true);
    connect(&m_debounceTimer, &QTimer::timeout, this, &MarkdownPreviewPane::launchAsyncRender);

    m_externalUrlHandler = [](const QUrl &u) { QDesktopServices::openUrl(u); };

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &MarkdownPreviewPane::applyTheme);
    applyTheme();
}

MarkdownPreviewPane::~MarkdownPreviewPane()
{
    m_debounceTimer.stop();
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
}

void MarkdownPreviewPane::setSource(const QString &markdown,
                                    const QString &baseDir,
                                    quint64 revision,
                                    bool immediate)
{
    m_pendingMarkdown = markdown;
    m_baseDir = baseDir;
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

void MarkdownPreviewPane::cancelPending()
{
    m_debounceTimer.stop();
    ++m_renderGen;
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
}

void MarkdownPreviewPane::clear()
{
    cancelPending();
    m_needsRenderOnShow = false;
    m_pendingMarkdown.clear();
    m_baseDir.clear();
    m_lastHtml.clear();
    m_anchoredLines.clear();
    m_browser->setAllowedLocalImages({});
    m_browser->clear();
    m_statusLabel->setText(tr("Pronto"));
}

void MarkdownPreviewPane::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
    const bool hadPending = m_debounceTimer.isActive() || (m_cancelFlag && !m_cancelFlag->load(std::memory_order_relaxed));
    cancelPending();
    if (hadPending && !m_pendingMarkdown.isEmpty())
        m_needsRenderOnShow = true;
}

void MarkdownPreviewPane::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    if (m_needsRenderOnShow && !m_pendingMarkdown.isEmpty()) {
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
    // Debounce adattivo: 25 ms per documenti ordinari (<= 1.500 righe: target <= 100 ms dopo l'ultimo tasto),
    // 160 ms per documenti molto grandi (> 1.500 righe, es. 5.000 righe) così la digitazione continua resta <= 16 ms!
    const int lineApprox = m_pendingMarkdown.count('\n');
    m_debounceTimer.setInterval(lineApprox > 1500 ? 160 : 25);
    m_debounceTimer.start();
}

void MarkdownPreviewPane::launchAsyncRender()
{
    const quint64 gen = ++m_renderGen;
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_cancelFlag = cancel;

    const QString text = m_pendingMarkdown;
    const QString base = m_baseDir;
    const quint64 rev = m_pendingRev;
    const ThemePalette pal = ThemeManager::instance().palette();
    const auto profilesSnap = LanguageRegistry::instance().snapshotProfiles();
    const double startedAt = Clock::nowMs();

    QPointer<MarkdownPreviewPane> guard(this);
    QThreadPool::globalInstance()->start([guard, gen, rev, cancel, text, base, pal, profilesSnap, startedAt] {
        static const QVector<LanguageProfile> emptyProfiles;
        MarkdownRenderResult res =
            MarkdownRenderer::render(text, base, pal, profilesSnap ? *profilesSnap : emptyProfiles, cancel);
        if (cancel->load(std::memory_order_relaxed) || !guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, gen, rev, res = std::move(res), startedAt]() mutable {
                if (guard)
                    guard->onRenderReady(gen, rev, std::move(res), startedAt);
            },
            Qt::QueuedConnection);
    });
}

void MarkdownPreviewPane::onRenderReady(quint64 gen, quint64 revision, MarkdownRenderResult res, double startedAtMs)
{
    if (gen != m_renderGen)
        return;
    if (isHidden()) {
        m_needsRenderOnShow = !m_pendingMarkdown.isEmpty();
        return;
    }
    m_lastHtml = res.html;
    m_anchoredLines = std::move(res.anchoredLines);
    m_lastRemoteBlocked = res.remoteImagesBlocked;
    m_displayedRev = revision;

    // Preserva la posizione di scorrimento durante l'aggiornamento live!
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
    emit previewUpdated(revision, elapsed);
}

void MarkdownPreviewPane::syncFromEditorScroll(int firstVisibleLine0, int totalLines)
{
    if (m_syncingScroll || !isVisible() || totalLines <= 1)
        return;
    QScrollBar *sb = m_browser->verticalScrollBar();
    const int maxV = sb->maximum();
    if (maxV <= 0)
        return;

    m_syncingScroll = true;
    if (!m_anchoredLines.isEmpty() && firstVisibleLine0 > 0) {
        auto it = std::upper_bound(m_anchoredLines.begin(), m_anchoredLines.end(), firstVisibleLine0);
        if (it != m_anchoredLines.begin()) {
            const int anchorLine = *(it - 1);
            // Usa scrollToAnchor se siamo vicini a un'ancora, con fallback proporzionale liscio
            if (firstVisibleLine0 - anchorLine <= 4) {
                m_browser->scrollToAnchor(QStringLiteral("l-%1").arg(anchorLine));
                m_syncingScroll = false;
                return;
            }
        }
    }
    const double frac = qBound(0.0, double(firstVisibleLine0) / double(qMax(1, totalLines - 1)), 1.0);
    sb->setValue(int(std::lround(frac * maxV)));
    m_syncingScroll = false;
}

void MarkdownPreviewPane::onAnchorClicked(const QUrl &url)
{
    const QString raw = url.toString().trimmed();
    if (raw.isEmpty())
        return;

    // 1) Ancora interna (#sezione)
    if (raw.startsWith('#')) {
        m_browser->scrollToAnchor(raw.mid(1));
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

void MarkdownPreviewPane::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_header->setStyleSheet(QStringLiteral(
                                "QWidget#MarkdownHeader { background: %1; border-bottom: 1px solid %2; }"
                                "QWidget#MarkdownHeader QLabel { color: %3; font-size: 12px; }")
                                .arg(p.panelBg.name(), p.border.name(), p.fg.name()));
    m_statusLabel->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 11px; }").arg(p.fgMuted.name()));
    m_browser->setStyleSheet(QStringLiteral("QTextBrowser { background: %1; color: %2; border: none; }")
                                 .arg(p.bg.name(), p.fg.name()));
    if (isVisible() && !m_pendingMarkdown.isEmpty())
        scheduleRender(true);
}
