#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

// Analisi locale e veloce del testo LaTeX vicino al cursore.
// Nessuna di queste funzioni tocca il disco o avvia processi.
namespace LatexContext {

enum class Kind { None, Command, Environment, Label, Citation, Path };

struct Completion {
    Kind kind = Kind::None;
    QString prefix;      // testo già digitato (per un comando include la barra)
    int prefixLength = 0; // in caratteri, da sostituire all'accettazione
    QString command;      // per Path: input, includegraphics, usepackage…
};

// Contesto di completamento dato il testo della riga prima del cursore.
Completion detect(const QString &lineBefore);

// Testo senza commenti (i caratteri commentati diventano spazi: le posizioni non cambiano).
QString withoutComments(const QString &source);

// Come sopra per i blocchi letterali (verbatim, lstlisting…): il contenuto diventa spazi, gli a capo restano.
QString withoutLiterals(const QString &source);
// true se la fine di "before" cade dentro un blocco letterale.
bool inLiteral(const QString &before);
// Posizione della graffa che chiude quella in "open", o -1.
int groupEnd(const QString &s, int open);

// true se il documento carica il pacchetto (fuori dai commenti).
bool usesPackage(const QString &source, const QString &package);
// Fine di \documentclass{…}, dove aggiungere un pacchetto; -1 se manca.
int packageInsertPoint(const QString &source);

// Titoli del documento, per la struttura navigabile. level: 0 = parte, 1 = capitolo, 2 = sezione…
struct Heading {
    int level = 0;
    int line = 0; // da 0
    QString title;
};
QVector<Heading> headings(const QString &source);

// Parole del testo composto: niente comandi, commenti, preambolo e formule (contate a parte).
struct WordCount {
    int words = 0, characters = 0, formulas = 0;
};
WordCount countWords(const QString &source);

// Tratti di prosa da controllare per l'ortografia in una riga: inizio e lunghezza in caratteri.
// formulas, se dato, conta le formule che cominciano nella riga.
QVector<QPair<int, int>> proseWords(const QString &line, bool &inMath, int *formulas = nullptr);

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
