#pragma once

#include <QString>
#include <QStringList>

// Analisi locale e veloce del testo LaTeX vicino al cursore.
// Nessuna di queste funzioni tocca il disco o avvia processi.
namespace LatexContext {

enum class Kind { None, Command, Environment, Label, Citation };

struct Completion {
    Kind kind = Kind::None;
    QString prefix;      // testo già digitato (per un comando include la barra)
    int prefixLength = 0; // in caratteri, da sostituire all'accettazione
};

// Contesto di completamento dato il testo della riga prima del cursore.
Completion detect(const QString &lineBefore);

// true se il cursore (alla fine di "before") si trova in modalità matematica.
// "before" è una finestra di testo che precede il cursore.
bool isMathMode(const QString &before);

// Motore da usare: "pdflatex", "xelatex" o "lualatex".
// Rispetta il commento magico "% !TEX program = ..." e riconosce fontspec.
QString detectEngine(const QString &source);

// Etichette (\label{...}) presenti nel testo.
QStringList labels(const QString &source);

// File .bib citati dal sorgente (\bibliography{a,b} o \addbibresource{a.bib}).
QStringList bibliographyFiles(const QString &source);

// Chiavi delle voci di un file .bib.
QStringList bibKeys(const QString &bibContent);

} // namespace LatexContext
