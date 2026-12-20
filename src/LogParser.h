#pragma once

#include <QString>
#include <QVector>

// Messaggio estratto dal log di (pdf|xe|lua)LaTeX compilato con -file-line-error.
struct LatexMessage {
    enum Severity { Error, Warning };
    Severity severity = Error;
    QString file;    // relativo alla cartella del progetto, senza "./"
    int line = 0;    // 1-based, 0 se sconosciuta
    QString message;
};

struct LogSummary {
    QVector<LatexMessage> errors;
    QVector<LatexMessage> warnings;
    bool undefinedReferences = false;
    bool rerunSuggested = false;
};

namespace LogParser {
// source: testo del documento principale, usato per ritrovare l'inizio di un
// argomento non chiuso ("Runaway argument?") quando TeX non indica la riga.
LogSummary parse(const QString &log, const QString &source = {});
}
