#pragma once

#include "CompletionIndex.h"

#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

// Formule pronte (informatica teorica + formule personali), richiamabili con \nome,
// con una parola chiave o dalla finestra «Inserisci formula» (Ctrl+M).
// Formato dei file: vedi resources/formule/informatica-teorica.txt.
class FormulaLibrary {
public:
    static FormulaLibrary &instance();

    static std::vector<CompletionEntry> parse(const QString &text);

    const std::vector<CompletionEntry> &all() const { return *m_entries; }

    // Suggerimenti mentre si scrive: prefix include la barra. Prima i nomi, poi le parole chiave (da 3 lettere).
    std::vector<const CompletionEntry *> byPrefix(const QString &prefix, int limit = 30) const;
    // Ricerca libera: ogni parola deve comparire in nome, descrizione, parole chiave o sezione (accenti ignorati).
    std::vector<const CompletionEntry *> search(const QString &query) const;

    // Rilegge il file personale, se esiste. I puntatori già consegnati restano validi.
    void reload();
    static QString userFilePath();
    static QString ensureUserFile();

private:
    FormulaLibrary();
    std::shared_ptr<const std::vector<CompletionEntry>> m_entries;
    std::vector<std::shared_ptr<const std::vector<CompletionEntry>>> m_retired;
};

// Aspetto leggibile di un modello LaTeX (\Sigma → Σ), solo per gli elenchi.
QString prettyMath(const QString &snippet);

// Modello da inserire fuori dalla matematica: aggiunge $ $ oppure \[ \] su riga propria.
QString wrapInMath(const CompletionEntry &entry, bool atLineStart);

// Comandi (\newcommand…) e ambienti (\newtheorem) definiti nel preambolo del documento.
struct DocumentMacros {
    std::vector<CompletionEntry> commands;
    std::vector<CompletionEntry> environments;
};
DocumentMacros parseDocumentMacros(const QString &preamble);
