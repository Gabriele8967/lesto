#pragma once

#include "LanguageProfile.h"
#include "ThemeManager.h"

#include <QByteArray>
#include <QFont>
#include <QSet>
#include <Qsci/qscilexer.h>
#include <Qsci/qscilexercustom.h>

// Evidenziatore incrementale con stato multi-riga (SCI_SETLINESTATE) per Rust, Go,
// TypeScript, Java, Kotlin, C#, PHP, Lua, Perl, R, Swift, Dart, Scala, Haskell,
// Assembly, TOML, INI, Makefile, Dockerfile, PowerShell e profili JSON utente.
class GenericCodeLexer : public QsciLexerCustom {
    Q_OBJECT
public:
    enum Style {
        Default = 0,
        Comment = 1,
        String = 2,
        Number = 3,
        Keyword = 4,
        Type = 5,
        Attribute = 6,
        Function = 7,
        Operator = 8,
    };

    explicit GenericCodeLexer(const LanguageProfile &profile, QObject *parent = nullptr);

    const char *language() const override { return m_langBytes.constData(); }
    QString description(int style) const override;
    void styleText(int start, int end) override;

private:
    QByteArray m_langBytes;
    QSet<QByteArray> m_keywords;
    QSet<QByteArray> m_types;
    QByteArray m_lineComment;
    QByteArray m_altLineComment;
    QByteArray m_blockStart;
    QByteArray m_blockEnd;
    bool m_caseInsensitive = false;
    bool m_nestedComments = false;
    bool m_supportsRawStrings = false;
    bool m_supportsBacktick = false;
    bool m_supportsTripleQuotes = false;
    bool m_isRust = false;
    bool m_isLua = false;
    bool m_isTomlIni = false;
    bool m_isMakefile = false;
    bool m_isDockerfile = false;
    bool m_isAssembly = false;
    bool m_isPhp = false;
    bool m_hasDollarVars = false;
    QByteArray m_lineBuf;
};

namespace CodeLexer {

// Crea l'evidenziatore più adatto al profilo (o nullptr per testo semplice).
QsciLexer *createForProfile(const LanguageProfile &profile, QObject *parent);

// Applica i colori della sintassi e il font al lexer (Chiaro o Scuro).
void applyTheme(QsciLexer *lexer, const ThemePalette &palette, const QFont &font);

// Evidenzia un blocco di codice in HTML usando i profili/lexer di Lesto (thread-safe, per anteprima Markdown).
QString highlightToHtml(const QString &code,
                        const QString &langHint,
                        const ThemePalette &palette,
                        const QVector<LanguageProfile> &profiles);

} // namespace CodeLexer
