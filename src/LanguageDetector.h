#pragma once

#include "LanguageProfile.h"

#include <QByteArray>
#include <QString>

struct IndentStyle {
    bool useTabs = false;
    int tabWidth = 4;
    bool fromEditorConfig = false;
    bool fromFileContent = false;
};

struct LanguageProposal {
    QString languageId;
    QString reason; // es. "shebang", "modeline", "contenuto"
};

// Modulo dedicato al rilevamento del linguaggio e dello stile di indentazione:
// - nome file (Makefile, Dockerfile, CMakeLists.txt, .bashrc, ecc.);
// - modeline (Vim / Emacs);
// - shebang (#!);
// - estensione (con .h riconosciuto come C++ in progetti C++ o con costrutti C++);
// - proposta discreta dal contenuto per fogli senza nome;
// - rilevamento stile indentazione da .editorconfig, dal contenuto esistente o dal profilo.
namespace LanguageDetector {

// Rileva l'ID del linguaggio per un file (usando percorso, contenuto e cartella progetto).
QString detectForFile(const QString &filePath,
                      const QByteArray &content = {},
                      const QString &projectDir = {});
// Overload thread-safe su istantanea immutabile dei profili (N6).
QString detectForFile(const QString &filePath,
                      const QByteArray &content,
                      const QString &projectDir,
                      const QVector<LanguageProfile> &profiles);

// Estrae il linguaggio dalla riga shebang (#!...) se presente.
QString detectFromShebang(const QByteArray &content);

// Estrae il linguaggio da una modeline Vim o Emacs nelle prime/ultime 5 righe.
QString detectFromModeline(const QByteArray &content);

// Verifica se un header .h va trattato come C++ (contenuto C++ o progetto C++).
bool isCppHeaderContext(const QString &filePath,
                        const QByteArray &content,
                        const QString &projectDir);

// Propone un linguaggio per un foglio senza nome analizzando il contenuto (vuoto se incerto).
LanguageProposal proposeFromContent(const QByteArray &content);

// Risolve lo stile di indentazione (tab/spazi e ampiezza 2/4/8):
// 1. .editorconfig (risalendo dalla cartella del file fino a root=true);
// 2. stile già presente nel file;
// 3. predefinito del profilo (es. Go e Makefile usano tab).
IndentStyle detectIndentStyle(const QString &filePath,
                              const QByteArray &content,
                              const LanguageProfile *profile);

// Risolve solo le regole .editorconfig applicabili a filePath (esposto per i test).
bool parseEditorConfigForFile(const QString &filePath, IndentStyle &out);

// Rileva lo stile di indentazione dal contenuto del file (esposto per i test).
bool detectIndentFromContent(const QByteArray &content, IndentStyle &out);

} // namespace LanguageDetector
