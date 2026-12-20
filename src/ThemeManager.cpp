#include "ThemeManager.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QFile>
#include <QMenu>
#include <QProcess>
#include <QSettings>
#include <QSignalBlocker>
#include <QStyleFactory>

#include <cmath>

namespace {

double linearChannel(double c)
{
    return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double relativeLuminance(const QColor &c)
{
    return 0.2126 * linearChannel(c.redF()) + 0.7152 * linearChannel(c.greenF()) + 0.0722 * linearChannel(c.blueF());
}

} // namespace

double ThemeManager::contrastRatio(const QColor &a, const QColor &b)
{
    const double l1 = relativeLuminance(a);
    const double l2 = relativeLuminance(b);
    const double hi = std::max(l1, l2);
    const double lo = std::min(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
}

ThemePalette ThemeManager::makePalette(bool dark)
{
    ThemePalette p;
    p.isDark = dark;
    if (!dark) {
        p.bg = QColor("#ffffff");
        p.panelBg = QColor("#f6f8fa");
        p.surfaceBg = QColor("#eef1f5");
        p.hoverBg = QColor("#e2e8f0");
        p.border = QColor("#cfd7e0");
        p.fg = QColor("#1b1f24");
        p.fgMuted = QColor("#505964");
        p.accentBg = QColor("#1558c0");
        p.accentFg = QColor("#ffffff");
        p.accentHover = QColor("#0f47a1");
        p.accentText = QColor("#1558c0");
        p.selectionBg = QColor("#cce0ff");
        p.selectionFg = QColor("#111827");
        p.caretLine = QColor("#f1f5fb");
        p.marginBg = QColor("#f6f8fa");
        p.marginFg = QColor("#505964");

        p.errorFg = QColor("#b31b1b");
        p.warningFg = QColor("#854d0e");
        p.successFg = QColor("#116329");
        p.infoBannerBg = QColor("#fef6d8");
        p.infoBannerFg = QColor("#4a3500");
        p.infoBannerBorder = QColor("#e5c870");

        p.diffAddBg = QColor("#e6ffec");
        p.diffAddFg = QColor("#114b23");
        p.diffDelBg = QColor("#ffebe9");
        p.diffDelFg = QColor("#8e1515");
        p.diffHunkBg = QColor("#ddf4ff");
        p.diffHunkFg = QColor("#0c4a6e");

        p.pdfFrameBg = QColor("#5a5d63");
        p.pdfFrameFg = QColor("#f5f5f5");

        p.synKeyword = QColor("#0044b3");
        p.synType = QColor("#0f5c5c");
        p.synString = QColor("#0e6027");
        p.synComment = QColor("#525c65");
        p.synNumber = QColor("#9a3412");
        p.synFunction = QColor("#6b21a8");
        p.synOperator = QColor("#334155");
        p.synPreproc = QColor("#9f1239");
        p.synLatexCmd = QColor("#0044b3");
        p.synLatexGroup = QColor("#9a3412");
        p.synLatexSymbol = QColor("#6b21a8");

        p.termBg = QColor("#ffffff");
        p.termFg = QColor("#1b1f24");
        p.termAnsi = {
            QColor("#1b1f24"), // 0 black
            QColor("#b31b1b"), // 1 red
            QColor("#116329"), // 2 green
            QColor("#854d0e"), // 3 yellow
            QColor("#1558c0"), // 4 blue
            QColor("#6b21a8"), // 5 magenta
            QColor("#0f5c5c"), // 6 cyan
            QColor("#505964"), // 7 white (readable on white)
            QColor("#4b5563"), // 8 bright black
            QColor("#c81e1e"), // 9 bright red
            QColor("#15803d"), // 10 bright green
            QColor("#92400e"), // 11 bright yellow
            QColor("#1d4ed8"), // 12 bright blue
            QColor("#7e22ce"), // 13 bright magenta
            QColor("#0e7490"), // 14 bright cyan
            QColor("#111827"), // 15 bright white
        };
    } else {
        p.bg = QColor("#181b20");
        p.panelBg = QColor("#1f232a");
        p.surfaceBg = QColor("#262b34");
        p.hoverBg = QColor("#303744");
        p.border = QColor("#373e4b");
        p.fg = QColor("#e6ebf2");
        p.fgMuted = QColor("#9aa5b4");
        p.accentBg = QColor("#1d5ed8");
        p.accentFg = QColor("#ffffff");
        p.accentHover = QColor("#256be8");
        p.accentText = QColor("#7ab3ff");
        p.selectionBg = QColor("#264f78");
        p.selectionFg = QColor("#ffffff");
        p.caretLine = QColor("#222730");
        p.marginBg = QColor("#1d2128");
        p.marginFg = QColor("#9aa5b4");

        p.errorFg = QColor("#ff7b72");
        p.warningFg = QColor("#e3b341");
        p.successFg = QColor("#56d364");
        p.infoBannerBg = QColor("#3b2f12");
        p.infoBannerFg = QColor("#fde68a");
        p.infoBannerBorder = QColor("#6e5620");

        p.diffAddBg = QColor("#163322");
        p.diffAddFg = QColor("#a7f3d0");
        p.diffDelBg = QColor("#3c1a1e");
        p.diffDelFg = QColor("#fecaca");
        p.diffHunkBg = QColor("#192c44");
        p.diffHunkFg = QColor("#bae6fd");

        p.pdfFrameBg = QColor("#111317");
        p.pdfFrameFg = QColor("#dce2ea");

        p.synKeyword = QColor("#79c0ff");
        p.synType = QColor("#56d4dd");
        p.synString = QColor("#7ee787");
        p.synComment = QColor("#9aa5b4");
        p.synNumber = QColor("#ffa657");
        p.synFunction = QColor("#d2a8ff");
        p.synOperator = QColor("#c9d1d9");
        p.synPreproc = QColor("#ff7b72");
        p.synLatexCmd = QColor("#79c0ff");
        p.synLatexGroup = QColor("#ffa657");
        p.synLatexSymbol = QColor("#d2a8ff");

        p.termBg = QColor("#14171c");
        p.termFg = QColor("#e6ebf2");
        p.termAnsi = {
            QColor("#9aa5b4"), // 0 black (readable on dark)
            QColor("#ff7b72"), // 1 red
            QColor("#56d364"), // 2 green
            QColor("#e3b341"), // 3 yellow
            QColor("#79c0ff"), // 4 blue
            QColor("#d2a8ff"), // 5 magenta
            QColor("#56d4dd"), // 6 cyan
            QColor("#d0d7de"), // 7 white
            QColor("#adbac7"), // 8 bright black
            QColor("#ffa198"), // 9 bright red
            QColor("#7ee787"), // 10 bright green
            QColor("#f2cc60"), // 11 bright yellow
            QColor("#a5d6ff"), // 12 bright blue
            QColor("#e2c5ff"), // 13 bright magenta
            QColor("#76e3ea"), // 14 bright cyan
            QColor("#f0f6fc"), // 15 bright white
        };
    }
    return p;
}

ThemeManager &ThemeManager::instance()
{
    static ThemeManager mgr;
    return mgr;
}

ThemeManager::ThemeManager()
{
    if (auto *app = qobject_cast<QApplication *>(QCoreApplication::instance())) {
        m_initialSystemPalette = app->palette();
        // Usa Fusion così la palette e lo stylesheet sono coerenti su tutti i desktop Linux.
        if (QStyle *fusion = QStyleFactory::create(QStringLiteral("Fusion")))
            app->setStyle(fusion);
    }
    m_palette = makePalette(false);
}

void ThemeManager::loadFromSettings()
{
    QSettings s;
    const QString v = s.value(QStringLiteral("ui/theme"), QStringLiteral("system")).toString().toLower();
    if (v == QLatin1String("dark"))
        m_mode = Mode::Dark;
    else if (v == QLatin1String("light"))
        m_mode = Mode::Light;
    else
        m_mode = Mode::System;
    refreshEffective(true);
}

void ThemeManager::setMode(Mode mode)
{
    m_mode = mode;
    QSettings s;
    const QString v = mode == Mode::Dark    ? QStringLiteral("dark")
                      : mode == Mode::Light ? QStringLiteral("light")
                                            : QStringLiteral("system");
    s.setValue(QStringLiteral("ui/theme"), v);
    refreshEffective(true);
}

bool ThemeManager::detectSystemDark() const
{
    // 1) Controlla la variabile d'ambiente opzionale per test o desktop personalizzati.
    const QByteArray envScheme = qgetenv("LESTO_SYSTEM_THEME").toLower();
    if (envScheme == "dark")
        return true;
    if (envScheme == "light")
        return false;

    // 2) Controlla GNOME/freedesktop color-scheme tramite gsettings se disponibile (veloce, non bloccante).
    const QByteArray gtkTheme = qgetenv("GTK_THEME").toLower();
    if (gtkTheme.contains("dark"))
        return true;

    // 3) Palette di sistema rilevata all'avvio da Qt.
    const QColor win = m_initialSystemPalette.color(QPalette::Window);
    const QColor txt = m_initialSystemPalette.color(QPalette::WindowText);
    return relativeLuminance(win) < relativeLuminance(txt);
}

void ThemeManager::refreshEffective(bool forceEmit)
{
    const bool wantDark = (m_mode == Mode::Dark) || (m_mode == Mode::System && detectSystemDark());
    const bool changed = (wantDark != m_effectiveDark);
    m_effectiveDark = wantDark;
    m_palette = makePalette(m_effectiveDark);
    applyToApplication();
    if (changed || forceEmit)
        emit themeChanged(m_effectiveDark);
}

void ThemeManager::applyToApplication()
{
    auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app)
        return;

    if (m_appliedValid && m_appliedDark == m_effectiveDark && !m_lastAppliedQss.isEmpty() &&
        app->styleSheet() == m_lastAppliedQss) {
        return;
    }

    const ThemePalette &p = m_palette;
    QPalette pal;
    pal.setColor(QPalette::Window, p.panelBg);
    pal.setColor(QPalette::WindowText, p.fg);
    pal.setColor(QPalette::Base, p.bg);
    pal.setColor(QPalette::AlternateBase, p.surfaceBg);
    pal.setColor(QPalette::ToolTipBase, p.surfaceBg);
    pal.setColor(QPalette::ToolTipText, p.fg);
    pal.setColor(QPalette::Text, p.fg);
    pal.setColor(QPalette::PlaceholderText, p.fgMuted);
    pal.setColor(QPalette::Button, p.surfaceBg);
    pal.setColor(QPalette::ButtonText, p.fg);
    pal.setColor(QPalette::BrightText, p.accentFg);
    pal.setColor(QPalette::Link, p.accentText);
    pal.setColor(QPalette::Highlight, p.selectionBg);
    pal.setColor(QPalette::HighlightedText, p.selectionFg);
    pal.setColor(QPalette::Mid, p.border);
    pal.setColor(QPalette::Dark, p.border);
    pal.setColor(QPalette::Shadow, p.border);

    pal.setColor(QPalette::Disabled, QPalette::WindowText, p.fgMuted);
    pal.setColor(QPalette::Disabled, QPalette::Text, p.fgMuted);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, p.fgMuted);

    app->setPalette(pal);

    const QString qss = QStringLiteral(R"(
        QMainWindow, QDialog, QMessageBox {
            background-color: %1;
            color: %2;
        }
        QMenuBar {
            background-color: %1;
            color: %2;
            border-bottom: 1px solid %4;
        }
        QMenuBar::item {
            padding: 4px 8px;
            background: transparent;
        }
        QMenuBar::item:selected {
            background-color: %5;
        }
        QMenu {
            background-color: %3;
            color: %2;
            border: 1px solid %4;
            padding: 4px 0px;
        }
        QMenu::item {
            padding: 5px 24px 5px 12px;
        }
        QMenu::item:selected {
            background-color: %6;
            color: %7;
        }
        QMenu::item:disabled {
            color: %10;
        }
        QMenu::separator {
            height: 1px;
            background: %4;
            margin: 4px 8px;
        }
        QToolBar {
            background-color: %1;
            color: %2;
            border: none;
            border-bottom: 1px solid %4;
            spacing: 6px;
            padding: 3px 6px;
        }
        QToolButton {
            color: %2;
            background: transparent;
            border: 1px solid transparent;
            border-radius: 4px;
            padding: 4px 8px;
        }
        QToolButton:hover {
            background-color: %5;
        }
        QToolButton:pressed {
            background-color: %4;
        }
        QToolButton:focus {
            border-color: %8;
        }
        QToolButton:disabled {
            color: %10;
        }
        QToolButton::menu-indicator {
            image: none;
            width: 0px;
        }
        QToolButton[dropdown="true"] {
            padding-right: 22px;
            background-image: url(:/icons/%13/chevron-down.svg);
            background-repeat: no-repeat;
            background-position: right center;
            background-origin: border;
        }
        QToolButton:checked {
            background-color: %6;
            color: %7;
            border-color: %4;
        }
        QToolButton[primary="true"] {
            background-color: %8;
            color: %9;
            font-weight: 600;
            padding: 4px 12px;
            border: none;
        }
        QToolButton[primary="true"]:hover {
            background-color: %11;
        }
        QToolButton[primary="true"]:focus {
            border: 1px solid %9;
        }
        QToolButton[primary="true"]:disabled {
            background-color: %3;
            color: %10;
        }
        QPushButton {
            background-color: %3;
            color: %2;
            border: 1px solid %4;
            border-radius: 4px;
            padding: 5px 12px;
        }
        QPushButton:hover {
            background-color: %5;
        }
        QPushButton:pressed {
            background-color: %4;
        }
        QPushButton:focus {
            border-color: %8;
        }
        QPushButton:disabled {
            background-color: %1;
            color: %10;
        }
        QPushButton[primary="true"] {
            background-color: %8;
            color: %9;
            border: none;
            font-weight: 600;
        }
        QPushButton[primary="true"]:hover {
            background-color: %11;
        }
        QPushButton[primary="true"]:disabled {
            background-color: %3;
            color: %10;
        }
        QTabWidget::pane {
            border: none;
            background-color: %12;
        }
        QTabBar {
            background-color: %1;
            qproperty-drawBase: 0;
        }
        QTabBar::tab {
            background-color: %1;
            color: %10;
            border: none;
            border-right: 1px solid %4;
            border-bottom: 1px solid %4;
            padding: 6px 12px;
            min-width: 72px;
        }
        QTabBar::tab:selected {
            background-color: %12;
            color: %2;
            border-bottom: 2px solid %8;
        }
        QTabBar::close-button {
            image: url(:/icons/%13/close.svg);
            subcontrol-position: right;
            border-radius: 3px;
            margin: 2px;
        }
        QTabBar::close-button:hover {
            image: url(:/icons/%13/close-hover.svg);
            background-color: %5;
        }
        QTabBar::tab:hover:!selected {
            background-color: %5;
            color: %2;
        }
        QLineEdit, QPlainTextEdit, QTextEdit, QComboBox, QSpinBox {
            background-color: %12;
            color: %2;
            border: 1px solid %4;
            border-radius: 3px;
            selection-background-color: %6;
            selection-color: %7;
        }
        QLineEdit {
            padding: 3px 6px;
        }
        QLineEdit:disabled, QComboBox:disabled {
            color: %10;
            background-color: %1;
        }
        QLineEdit:focus, QPlainTextEdit:focus, QComboBox:focus {
            border-color: %8;
        }
        QTreeView, QTreeWidget, QListView, QListWidget {
            background-color: %1;
            color: %2;
            border: none;
            outline: none;
        }
        QTreeView::item, QTreeWidget::item, QListWidget::item {
            padding: 3px 4px;
        }
        QTreeView::item:hover, QTreeWidget::item:hover, QListWidget::item:hover {
            background-color: %5;
        }
        QTreeView::item:selected, QTreeWidget::item:selected, QListWidget::item:selected {
            background-color: %6;
            color: %7;
        }
        QTreeView::branch:has-children:!has-siblings:closed,
        QTreeView::branch:closed:has-children:has-siblings {
            image: url(:/icons/%13/chevron-right.svg);
        }
        QTreeView::branch:open:has-children:!has-siblings,
        QTreeView::branch:open:has-children:has-siblings {
            image: url(:/icons/%13/chevron-down.svg);
        }
        QCheckBox {
            spacing: 6px;
        }
        QCheckBox::indicator, QListWidget::indicator {
            width: 14px;
            height: 14px;
            border: 1px solid %10;
            border-radius: 3px;
            background-color: %12;
        }
        QCheckBox::indicator:hover, QListWidget::indicator:hover {
            border-color: %8;
        }
        QCheckBox::indicator:checked, QListWidget::indicator:checked {
            image: url(:/icons/%13/check.svg);
            background-color: %8;
            border-color: %8;
        }
        QCheckBox::indicator:indeterminate, QListWidget::indicator:indeterminate {
            background-color: %6;
            border-color: %8;
        }
        QSplitter::handle {
            background-color: %4;
        }
        QSplitter::handle:horizontal {
            width: 1px;
        }
        QSplitter::handle:vertical {
            height: 1px;
        }
        QStatusBar {
            background-color: %1;
            color: %2;
            border-top: 1px solid %4;
        }
        QStatusBar::item {
            border: none;
        }
        QToolTip {
            background-color: %3;
            color: %2;
            border: 1px solid %4;
            padding: 4px 6px;
        }
        QScrollBar:vertical {
            background: transparent;
            width: 10px;
            margin: 0;
        }
        QScrollBar::handle:vertical {
            background: %4;
            min-height: 24px;
            border-radius: 4px;
            margin: 1px;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0;
        }
        QScrollBar:horizontal {
            background: transparent;
            height: 10px;
            margin: 0;
        }
        QScrollBar::handle:horizontal {
            background: %4;
            min-width: 24px;
            border-radius: 4px;
            margin: 1px;
        }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {
            width: 0;
        }
    )")
                            .arg(p.panelBg.name())     // %1
                            .arg(p.fg.name())          // %2
                            .arg(p.surfaceBg.name())   // %3
                            .arg(p.border.name())      // %4
                            .arg(p.hoverBg.name())     // %5
                            .arg(p.selectionBg.name()) // %6
                            .arg(p.selectionFg.name()) // %7
                            .arg(p.accentBg.name())    // %8
                            .arg(p.accentFg.name())    // %9
                            .arg(p.fgMuted.name())     // %10
                            .arg(p.accentHover.name()) // %11
                            .arg(p.bg.name())          // %12
                            .arg(p.isDark ? QStringLiteral("dark") : QStringLiteral("light")); // %13

    m_appliedValid = true;
    m_appliedDark = m_effectiveDark;
    m_lastAppliedQss = qss;
    app->setStyleSheet(qss);
}

void ThemeManager::populateThemeMenu(QMenu *themeMenu)
{
    if (!themeMenu)
        return;
    auto *group = new QActionGroup(themeMenu);
    QAction *lightAct = themeMenu->addAction(tr("Chiaro"));
    QAction *darkAct = themeMenu->addAction(tr("Scuro"));
    QAction *sysAct = themeMenu->addAction(tr("Segui il sistema"));
    for (QAction *a : {lightAct, darkAct, sysAct}) {
        a->setCheckable(true);
        group->addAction(a);
    }
    auto sync = [this, lightAct, darkAct, sysAct] {
        QSignalBlocker b1(lightAct), b2(darkAct), b3(sysAct);
        lightAct->setChecked(m_mode == Mode::Light);
        darkAct->setChecked(m_mode == Mode::Dark);
        sysAct->setChecked(m_mode == Mode::System);
    };
    sync();
    connect(lightAct, &QAction::triggered, this, [this] { setMode(Mode::Light); });
    connect(darkAct, &QAction::triggered, this, [this] { setMode(Mode::Dark); });
    connect(sysAct, &QAction::triggered, this, [this] { setMode(Mode::System); });
    connect(this, &ThemeManager::themeChanged, themeMenu, [sync](bool) { sync(); });
}
