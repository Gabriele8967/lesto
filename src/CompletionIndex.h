#pragma once

#include <QString>
#include <QStringList>
#include <vector>

// Indice in memoria dei comandi, ambienti e simboli LaTeX più comuni.
// È la prima sorgente dei suggerimenti: risponde in microsecondi e non
// dipende da TexLab, che in seguito aggiungerà etichette e citazioni del progetto.
struct CompletionEntry {
    QString trigger;  // "\\frac" oppure, per gli ambienti, "itemize"
    QString snippet;  // modello con campi $1 o ${1:testo}, e uscita $0; "$$" è un dollaro letterale
    QString detail;   // breve descrizione in italiano
    QString package;  // pacchetto richiesto, se noto
    bool mathOnly = false;
    int priority = 0; // più alto = più in alto nell'elenco
    // Solo per le formule pronte (FormulaLibrary)
    bool formula = false;
    bool display = false; // centrata su riga propria: \[ ... \]
    QString section;
    QStringList keywords;
};

class CompletionIndex {
public:
    static const CompletionIndex &instance();

    // Comandi che iniziano con prefix (che include la barra). In modalità
    // testo le voci solo matematiche scendono in fondo.
    std::vector<const CompletionEntry *> commands(const QString &prefix, bool mathMode, int limit = 40) const;

    // Ambienti per \begin{...}.
    std::vector<const CompletionEntry *> environments(const QString &prefix, int limit = 40) const;

    // Corpo predefinito di un ambiente (per esempio "\\item $0" per itemize).
    QString environmentBody(const QString &env) const;

    int size() const { return int(m_commands.size() + m_envs.size()); }

private:
    CompletionIndex();
    std::vector<CompletionEntry> m_commands; // ordinati per trigger
    std::vector<CompletionEntry> m_envs;     // ordinati per trigger
};

// Un campo di un modello espanso: posizioni in caratteri relative all'inizio del testo.
struct SnippetField {
    int number = 0; // 1..9, 0 = uscita
    int start = 0;
    int length = 0; // > 0 se il campo ha un testo già compilato
};

struct ExpandedSnippet {
    QString text;
    std::vector<SnippetField> fields; // in ordine di apparizione
};

// Espande un modello: sostituisce \n con l'indentazione data e raccoglie i campi.
ExpandedSnippet expandSnippet(const QString &snippet, const QString &indent);
