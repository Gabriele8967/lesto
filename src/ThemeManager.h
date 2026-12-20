#pragma once

#include <QColor>
#include <QObject>
#include <QPalette>
#include <QString>

#include <array>

class QMenu;

struct ThemePalette {
    bool isDark = false;

    // Interfaccia generale
    QColor bg;          // sfondo editor / contenuti principali
    QColor panelBg;     // barra laterale, barra inferiore, barre degli strumenti
    QColor surfaceBg;   // intestazioni, schede inattive, input, popup
    QColor hoverBg;     // passaggio mouse
    QColor border;
    QColor fg;          // testo principale
    QColor fgMuted;     // testo secondario, numeri di riga, metadati
    QColor accentBg;    // pulsante principale (Esegui / Compila)
    QColor accentFg;    // testo su accentBg
    QColor accentHover;
    QColor accentText;  // testo / collegamenti / badge colorati su bg e panelBg
    QColor selectionBg;
    QColor selectionFg;
    QColor caretLine;
    QColor marginBg;
    QColor marginFg;

    // Stato e messaggi
    QColor errorFg;
    QColor warningFg;
    QColor successFg;
    QColor infoBannerBg;
    QColor infoBannerFg;
    QColor infoBannerBorder;

    // Differenze Git
    QColor diffAddBg;
    QColor diffAddFg;
    QColor diffDelBg;
    QColor diffDelFg;
    QColor diffHunkBg;
    QColor diffHunkFg;

    // Cornice visualizzatore PDF
    QColor pdfFrameBg;
    QColor pdfFrameFg;

    // Sintassi editor
    QColor synKeyword;
    QColor synType;
    QColor synString;
    QColor synComment;
    QColor synNumber;
    QColor synFunction;
    QColor synOperator;
    QColor synPreproc;
    QColor synLatexCmd;
    QColor synLatexGroup;
    QColor synLatexSymbol;

    // Terminale (sfondo, testo, 16 colori ANSI)
    QColor termBg;
    QColor termFg;
    std::array<QColor, 16> termAnsi;
};

// Gestore del tema: Chiaro / Scuro / Segui il sistema, persistente in QSettings
// e applicato immediatamente senza riavvio.
class ThemeManager : public QObject {
    Q_OBJECT
public:
    enum class Mode { Light, Dark, System };
    Q_ENUM(Mode)

    static ThemeManager &instance();

    void loadFromSettings();
    Mode mode() const { return m_mode; }
    void setMode(Mode mode);

    bool isDarkEffective() const { return m_effectiveDark; }
    const ThemePalette &palette() const { return m_palette; }

    // Calcolo del contrasto WCAG 2.1 tra due colori (usato anche nei test).
    static double contrastRatio(const QColor &a, const QColor &b);
    static ThemePalette makePalette(bool dark);

    // Applica QPalette + stylesheet globale a QApplication.
    void applyToApplication();

    // Popola il sottomenu "Tema" (Chiaro / Scuro / Segui il sistema) sincronizzato con la modalità corrente.
    void populateThemeMenu(QMenu *themeMenu);

signals:
    void themeChanged(bool isDark);

private:
    ThemeManager();
    bool detectSystemDark() const;
    void refreshEffective(bool forceEmit = false);

    Mode m_mode = Mode::System;
    bool m_effectiveDark = false;
    bool m_appliedValid = false;
    bool m_appliedDark = false;
    QString m_lastAppliedQss;
    ThemePalette m_palette;
    QPalette m_initialSystemPalette;
};
