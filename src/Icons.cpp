#include "Icons.h"

#include "ThemeManager.h"

#include <QAbstractButton>
#include <QAction>
#include <QHash>
#include <QIconEngine>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QSvgRenderer>

#include <algorithm>

namespace Icons {
namespace {

const char *pathFor(Id id)
{
    switch (id) {
    case Id::Close: return "M4.5 4.5l7 7M11.5 4.5l-7 7";
    case Id::ChevronDown: return "M4.5 6.5l3.5 3.5 3.5-3.5";
    case Id::ChevronRight: return "M6.5 4.5l3.5 3.5-3.5 3.5";
    case Id::ChevronUp: return "M4.5 9.5l3.5-3.5 3.5 3.5";
    case Id::ArrowUp: return "M8 12.5v-9M4.5 7l3.5-3.5 3.5 3.5";
    case Id::ArrowDown: return "M8 3.5v9M4.5 9l3.5 3.5 3.5-3.5";
    case Id::Refresh: return "M12.8 6.5a5 5 0 1 0 .2 2.5M13 3v3.5h-3.5";
    case Id::Plus: return "M8 3.5v9M3.5 8h9";
    case Id::Folder:
        return "M2.5 4.5c0-.6.4-1 1-1h3l1.5 1.5h4.5c.6 0 1 .4 1 1v6c0 .6-.4 1-1 1h-9c-.6 0-1-.4-1-1z";
    case Id::File: return "M4.5 2.5h4.5l2.5 2.5v8.5h-7zM9 2.5V5h2.5";
    case Id::Branch: return "M5 3v10M11 6.5a1.5 1.5 0 1 0 0-3 1.5 1.5 0 0 0 0 3zM11 6.5c0 2.5-6 2-6 4.5";
    case Id::Check: return "M3.5 8.5l3 3 6-7";
    case Id::Sidebar:
        return "M2.5 3.5c0-.6.4-1 1-1h9c.6 0 1 .4 1 1v9c0 .6-.4 1-1 1h-9c-.6 0-1-.4-1-1zM6 2.5v11";
    case Id::PopOut:
        return "M9 3h4v4M13 3L7.5 8.5M12 9.5v3c0 .6-.4 1-1 1H3.5c-.6 0-1-.4-1-1V5c0-.6.4-1 1-1h3";
    case Id::TabView:
        return "M2.5 4.5c0-.6.4-1 1-1h9c.6 0 1 .4 1 1v8c0 .6-.4 1-1 1h-9c-.6 0-1-.4-1-1zM2.5 6.5h11M7.5 3.5v3";
    }
    return "";
}

QColor colorFor(Tone tone)
{
    const ThemePalette &p = ThemeManager::instance().palette();
    switch (tone) {
    case Tone::Normal: return p.fg;
    case Tone::Accent: return p.accentText;
    case Tone::Muted: break;
    }
    return p.fgMuted;
}

QByteArray svgFor(Id id, const QColor &color)
{
    return QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\" fill=\"none\" "
                             "stroke-width=\"1.5\" stroke-linecap=\"round\" stroke-linejoin=\"round\" stroke=\"") +
           color.name().toLatin1() + QByteArrayLiteral("\"><path d=\"") + pathFor(id) +
           QByteArrayLiteral("\"/></svg>");
}

class SvgIconEngine final : public QIconEngine {
public:
    explicit SvgIconEngine(QByteArray svg) : m_svg(std::move(svg)) {}

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        if (!painter || rect.isEmpty())
            return;
        QSvgRenderer r(m_svg);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        if (mode == QIcon::Disabled)
            painter->setOpacity(0.45);
        r.render(painter, QRectF(rect));
        painter->restore();
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override
    {
        const qreal dpr = qMax<qreal>(1.0, scale);
        // Qt chiede l'icona a ogni ridisegno del pulsante: l'SVG si interpreta una volta per dimensione.
        const QString key = QStringLiteral("%1x%2@%3/%4").arg(size.width()).arg(size.height()).arg(dpr).arg(int(mode));
        if (const auto it = m_rendered.constFind(key); it != m_rendered.constEnd())
            return *it;
        const QSize phys(qMax(1, qRound(size.width() * dpr)), qMax(1, qRound(size.height() * dpr)));
        QPixmap pm(phys);
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        QPainter painter(&pm);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        painter.end();
        if (m_rendered.size() >= 8)
            m_rendered.clear();
        m_rendered.insert(key, pm);
        return pm;
    }

    QIconEngine *clone() const override { return new SvgIconEngine(m_svg); }

private:
    QByteArray m_svg;
    QHash<QString, QPixmap> m_rendered;
};

struct Binding {
    QPointer<QAbstractButton> button;
    Id id;
    Tone tone;
};

QList<Binding> &bindings()
{
    static QList<Binding> list;
    return list;
}

void ensureThemeHook()
{
    static bool hooked = false;
    if (hooked)
        return;
    hooked = true;
    QObject::connect(&ThemeManager::instance(), &ThemeManager::themeChanged, [] {
        QList<Binding> &list = bindings();
        for (int i = list.size() - 1; i >= 0; --i) {
            if (!list[i].button)
                list.removeAt(i);
            else
                list[i].button->setIcon(icon(list[i].id, list[i].tone));
        }
    });
}

} // namespace

QIcon icon(Id id, Tone tone)
{
    const QColor color = colorFor(tone);
    static QHash<QString, QIcon> cache;
    const QString key = QString::number(int(id)) + QLatin1Char('/') + color.name();
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return *it;
    if (cache.size() >= 128)
        cache.clear();
    QIcon ic(new SvgIconEngine(svgFor(id, color)));
    cache.insert(key, ic);
    return ic;
}

void bind(QAbstractButton *button, Id id, Tone tone)
{
    if (!button)
        return;
    ensureThemeHook();
    button->setIcon(icon(id, tone));
    button->setIconSize(QSize(16, 16));
    for (Binding &b : bindings()) {
        if (b.button == button) {
            b.id = id;
            b.tone = tone;
            return;
        }
    }
    bindings().append({button, id, tone});
    QObject::connect(button, &QObject::destroyed, button, [button] {
        QList<Binding> &list = bindings();
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [button](const Binding &b) { return !b.button || b.button == button; }),
                   list.end());
    });
}

void bindClearButton(QLineEdit *edit)
{
    if (!edit)
        return;
    auto apply = [edit] {
        // L'azione di svuotamento è creata da Qt; le si dà l'icona neutra di Lesto al posto di quella di sistema.
        for (QAction *a : edit->findChildren<QAction *>())
            if (a->objectName() == QLatin1String("_q_qlineeditclearaction"))
                a->setIcon(icon(Id::Close));
    };
    apply();
    QObject::connect(&ThemeManager::instance(), &ThemeManager::themeChanged, edit, apply);
}

} // namespace Icons
