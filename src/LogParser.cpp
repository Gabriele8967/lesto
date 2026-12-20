#include "LogParser.h"

#include <QRegularExpression>
#include <QStringList>

namespace LogParser {

static QString cleanFile(QString f)
{
    if (f.startsWith("./"))
        f = f.mid(2);
    return f;
}

LogSummary parse(const QString &log, const QString &source)
{
    LogSummary s;
    // TeX spezza le righe del log a 79 caratteri: per i messaggi brevi è sufficiente
    // leggere la riga e, se serve, la successiva.
    const QStringList lines = log.split('\n');
    static const QRegularExpression fileLine(QStringLiteral("^(.*\\.(?:tex|sty|cls|ltx|bbl|dtx)):(\\d+): (.*)$"));
    static const QRegularExpression bang(QStringLiteral("^! (.*)$"));
    static const QRegularExpression lnum(QStringLiteral("^l\\.(\\d+)"));
    static const QRegularExpression warn(QStringLiteral("^(?:LaTeX|Package (\\S+)) Warning: (.*)$"));
    static const QRegularExpression onLine(QStringLiteral("on input line (\\d+)\\.?"));

    for (int i = 0; i < lines.size(); ++i) {
        const QString &l = lines.at(i);
        if (auto m = fileLine.match(l); m.hasMatch()) {
            LatexMessage msg;
            msg.file = cleanFile(m.captured(1));
            msg.line = m.captured(2).toInt();
            msg.message = m.captured(3).trimmed();
            s.errors.push_back(msg);
            continue;
        }
        if (auto m = bang.match(l); m.hasMatch()) {
            // Errore senza file:riga (per esempio "Emergency stop"): cerca "l.N" più avanti.
            LatexMessage msg;
            msg.message = m.captured(1).trimmed();
            for (int j = i + 1; j < qMin(lines.size(), i + 12); ++j) {
                if (auto lm = lnum.match(lines.at(j)); lm.hasMatch()) {
                    msg.line = lm.captured(1).toInt();
                    break;
                }
            }
            s.errors.push_back(msg);
            continue;
        }
        if (auto m = warn.match(l); m.hasMatch()) {
            LatexMessage msg;
            msg.severity = LatexMessage::Warning;
            QString text = m.captured(2);
            // il messaggio continua sulle righe successive fino alla riga vuota
            for (int j = i + 1; j < lines.size() && !lines.at(j).trimmed().isEmpty() && j < i + 4; ++j)
                text += ' ' + lines.at(j).trimmed();
            if (auto om = onLine.match(text); om.hasMatch())
                msg.line = om.captured(1).toInt();
            msg.message = text.simplified();
            if (msg.message.contains("undefined", Qt::CaseInsensitive) &&
                (msg.message.contains("Reference") || msg.message.contains("Citation")))
                s.undefinedReferences = true;
            if (msg.message.contains("Rerun"))
                s.rerunSuggested = true;
            s.warnings.push_back(msg);
        }
    }
    // Il primo errore utile è quello con file e riga; "Emergency stop" segue sempre un altro errore.
    if (s.errors.size() > 1) {
        QVector<LatexMessage> filtered;
        for (const auto &e : s.errors)
            if (!e.message.startsWith("Emergency stop") && !e.message.startsWith("==> Fatal error"))
                filtered.push_back(e);
        if (!filtered.isEmpty())
            s.errors = filtered;
    }
    // Argomento non chiuso: TeX non dà la riga, ma stampa l'inizio dell'argomento.
    if (!s.errors.isEmpty() && s.errors.first().line == 0 && !source.isEmpty()) {
        const int r = lines.indexOf(QStringLiteral("Runaway argument?"));
        if (r >= 0 && r + 1 < lines.size()) {
            QString frag = lines.at(r + 1);
            int cut = 0;
            while (cut < frag.size() && frag.at(cut) != ' ' && (cut == 0 || frag.at(cut) != '\\'))
                ++cut;
            frag = frag.left(qMin(cut, 40));
            if (frag.size() >= 2) {
                const int idx = source.lastIndexOf(frag);
                if (idx >= 0) {
                    LatexMessage &e = s.errors.first();
                    e.line = int(source.left(idx).count('\n')) + 1;
                    e.message += QStringLiteral(" (argomento aperto qui e mai chiuso)");
                }
            }
        }
    }
    return s;
}

} // namespace LogParser
