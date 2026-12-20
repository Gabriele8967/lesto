#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

struct LatexRootResolution {
    QString mainRelPath;          // percorso relativo alla cartella progetto
    QStringList candidateRoots;   // se > 1 e nessuno scelto/ricordato, chiedere all'utente (spec §6.1)
    bool needsUserChoice = false;
};

struct LatexProjectIndex {
    QStringList includedRelFiles; // main + tutti i file inclusi (\input, \include, \subfile)
    QStringList labels;           // tutte le \label{} nel progetto
    QStringList bibKeys;          // tutte le chiavi bibliografiche dei .bib inclusi
};

// Analisi di progetti LaTeX multi-file (spec §6):
// - individuazione del documento principale (\documentclass, % !TEX root, grafo \input/\include);
// - segnalazione di ambiguità quando più documenti principali includono lo stesso capitolo;
// - estrazione cross-file di etichette e chiavi bibliografiche (usando le bozze aperte non salvate).
namespace LatexProject {

// Legge il commento magico "% !TEX root = ..." se presente nelle prime righe.
QString parseMagicRoot(const QString &source);

// Estrae i percorsi inclusi con \input{...}, \include{...}, \subfile{...}.
QStringList parseIncludedFiles(const QString &source);

// Verifica se il sorgente contiene \documentclass (non commentato).
bool hasDocumentClass(const QString &source);

// Risolve il documento principale per currentAbsFile dentro projectDir.
// rememberedRelRoot: scelta già salvata dall'utente per questo capitolo/progetto (se presente).
LatexRootResolution resolveMainDocument(const QString &projectDir,
                                        const QString &currentAbsFile,
                                        const QString &rememberedRelRoot = {});

// Indicizza tutti i file inclusi a partire da mainRelPath, tenendo conto delle bozze aperte.
LatexProjectIndex indexProject(const QString &projectDir,
                               const QString &mainRelPath,
                               const QHash<QString, QByteArray> &openOverlays = {});

} // namespace LatexProject
