#pragma once

#include "LanguageDetector.h"
#include "LanguageProfile.h"

#include <QString>
#include <QStringList>

// Modulo dedicato all'indentazione automatica, chiusura automatica parentesi/virgolette
// e commento/scommento (Ctrl+/), guidato esclusivamente dal LanguageProfile e da IndentStyle.
namespace AutoIndent {

struct NewlineEdit {
    QString insertText;          // testo da inserire al cursore
    int cursorOffset = 0;        // offset (in QChar) dentro insertText dove posizionare il cursore
    int consumeRightChars = 0;   // eventuali spazi a destra del cursore da assorbire
};

struct DedentEdit {
    enum Kind { None, ReplaceLinePrefix, SkipToNextLineEnd };
    Kind kind = None;
    int replaceStartCol = 0;     // in QChar dalla colonna 0 della riga corrente
    int replaceEndCol = 0;
    QString replacement;
};

struct AutoCloseEdit {
    enum Kind { None, InsertPair, SkipOver, WrapSelection, DeletePair };
    Kind kind = None;
    QString insertText;
    int cursorOffset = 0;
};

struct BlockEdit {
    bool changed = false;
    QStringList newLines;
};

// Restituisce l'unità di indentazione ("\t" o N spazi).
QString indentUnit(const IndentStyle &style);

// Estrae gli spazi/tab iniziali di una riga.
QString leadingWhitespace(const QString &line);

// Riduce l'indentazione di un livello rispettando tab/spazi.
QString dedentOneLevel(const QString &indent, const IndentStyle &style);

// Rimuove stringhe e commenti da una riga così parentesi/due punti al loro interno vengono ignorati.
QString stripStringsAndComments(const QString &line, const LanguageProfile &profile);

// Calcola l'edit per Invio (Return), inclusa apertura su 3 righe fra { e }, aumento e rientro dopo return/break/pass.
NewlineEdit computeNewline(const QString &currentLine,
                           int cursorCol,
                           const LanguageProfile &profile,
                           const IndentStyle &style);

// Calcola il rientro automatico alla digitazione di }, ), ], \end{}, </tag>, o di un delimitatore
// (spazio, ':', ';', '(', ')', '#') che conferma una parola chiave completa di rientro (N11 / c4.sh).
DedentEdit computeElectricDedent(const QString &currentLine,
                                 int cursorCol,
                                 const QString &nextLine,
                                 const QString &typedChar,
                                 const LanguageProfile &profile,
                                 const IndentStyle &style,
                                 bool balancedBraceAhead = false,
                                 const QStringList &prevLines = {});

// Allinea una parola chiave completa di rientro (es. "fi", "done", "end", "else") alla pressione di Invio (N11).
DedentEdit computeNewlineKeywordDedent(const QString &currentLine,
                                       const QStringList &prevLines,
                                       const LanguageProfile &profile,
                                       const IndentStyle &style);

// Calcola chiusura automatica parentesi/virgolette, scavalcamento chiusura già presente e avvolgimento selezione.
AutoCloseEdit computeAutoClose(const QString &currentLine,
                               int cursorCol,
                               const QString &typedChar,
                               bool hasSelection,
                               const QString &selectedText,
                               const LanguageProfile &profile);

// Verifica se Backspace fra una coppia vuota () [] {} "" '' `` deve rimuovere entrambi i caratteri.
bool shouldBackspacePair(const QString &currentLine, int cursorCol, const LanguageProfile &profile);

// Commenta o scommenta righe o selezione secondo il profilo linguaggio (Ctrl+/).
BlockEdit computeToggleComment(const QStringList &lines, const LanguageProfile &profile);

// Indenta (Tab) o de-indenta (Shift+Tab) un blocco di righe.
BlockEdit computeIndentBlock(const QStringList &lines, bool unindent, const IndentStyle &style);

} // namespace AutoIndent
