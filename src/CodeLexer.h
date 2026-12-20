#pragma once

#include "LanguageProfile.h"
#include "ThemeManager.h"

#include <QFont>
#include <QSet>
#include <Qsci/qscilexer.h>
#include <Qsci/qscilexercustom.h>

// Evidenziatore generico per Rust, Go e qualsiasi linguaggio definito tramite JSON.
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
    QSet<QString> m_keywords;
    QSet<QString> m_types;
    QString m_lineComment;
    QString m_blockStart;
    QString m_blockEnd;
    bool m_isRust = false;
};

namespace CodeLexer {

// Crea l'evidenziatore più adatto al profilo (o nullptr per testo semplice).
QsciLexer *createForProfile(const LanguageProfile &profile, QObject *parent);

// Applica i colori della sintassi e il font al lexer (Chiaro o Scuro).
void applyTheme(QsciLexer *lexer, const ThemePalette &palette, const QFont &font);

} // namespace CodeLexer
