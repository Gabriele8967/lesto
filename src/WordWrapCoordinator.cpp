#include "WordWrapCoordinator.h"

#include "LatexEditor.h"

#include <QAction>
#include <QCoreApplication>
#include <QHash>
#include <QKeySequence>
#include <QMenu>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>

namespace {

struct WordWrapPrefsCache {
    QString scope;
    QHash<QString, bool> pending;
    QTimer *flushTimer = nullptr;
    bool quitHooked = false;
};

WordWrapPrefsCache &prefsCache()
{
    static WordWrapPrefsCache c;
    return c;
}

QString currentScope()
{
    return QCoreApplication::organizationName() + QLatin1Char('\x1f') + QCoreApplication::applicationName();
}

} // namespace

WordWrapCoordinator::WordWrapCoordinator(std::function<LatexEditor *()> activeEditorProvider, QObject *parent)
    : QObject(parent), m_activeEditor(std::move(activeEditorProvider))
{
}

QAction *WordWrapCoordinator::attachMenuAction(QMenu *viewMenu)
{
    if (!viewMenu)
        return nullptr;
    m_action = viewMenu->addAction(tr("A capo automatico"));
    m_action->setCheckable(true);
    m_action->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Z));
    connect(m_action, &QAction::toggled, this, [this](bool on) {
        if (LatexEditor *ed = m_activeEditor ? m_activeEditor() : nullptr) {
            ed->setWordWrapEnabled(on);
            setSavedForLanguage(ed->languageId(), on);
        }
    });
    return m_action;
}

void WordWrapCoordinator::syncForDocument(const DocumentRecord *doc)
{
    if (!m_action)
        return;
    QSignalBlocker b(m_action);
    const bool hasEditor = doc && doc->kind == DocumentKind::Text && doc->editor != nullptr;
    m_action->setEnabled(hasEditor);
    m_action->setChecked(hasEditor && doc->editor->wordWrapEnabled());
}

bool WordWrapCoordinator::defaultForLanguage(const QString &langId)
{
    return langId == QLatin1String("latex") || langId == QLatin1String("markdown") ||
           langId == QLatin1String("text") || langId.isEmpty();
}

bool WordWrapCoordinator::savedForLanguage(const QString &langId)
{
    const QString normLang = langId.isEmpty() ? QStringLiteral("text") : langId;
    WordWrapPrefsCache &c = prefsCache();
    if (c.scope == currentScope()) {
        const auto it = c.pending.constFind(normLang);
        if (it != c.pending.constEnd())
            return *it;
    }
    const QString key = QStringLiteral("editor/wordWrap/%1").arg(normLang);
    QSettings s;
    if (s.contains(key))
        return s.value(key).toBool();
    return defaultForLanguage(langId);
}

void WordWrapCoordinator::flushPreferences()
{
    WordWrapPrefsCache &c = prefsCache();
    if (c.flushTimer)
        c.flushTimer->stop();
    if (c.pending.isEmpty())
        return;
    if (c.scope == currentScope()) {
        QSettings s;
        for (auto it = c.pending.constBegin(); it != c.pending.constEnd(); ++it)
            s.setValue(QStringLiteral("editor/wordWrap/%1").arg(it.key()), it.value());
    }
    c.pending.clear();
}

void WordWrapCoordinator::setSavedForLanguage(const QString &langId, bool enabled)
{
    const QString normLang = langId.isEmpty() ? QStringLiteral("text") : langId;
    WordWrapPrefsCache &c = prefsCache();
    const QString scope = currentScope();
    if (c.scope != scope) {
        c.pending.clear();
        c.scope = scope;
    }
    c.pending.insert(normLang, enabled);

    QCoreApplication *app = QCoreApplication::instance();
    if (!app) {
        flushPreferences();
        return;
    }
    if (!c.flushTimer) {
        c.flushTimer = new QTimer(app);
        c.flushTimer->setSingleShot(true);
        c.flushTimer->setInterval(400);
        QObject::connect(c.flushTimer, &QTimer::timeout, [] { WordWrapCoordinator::flushPreferences(); });
    }
    if (!c.quitHooked) {
        c.quitHooked = true;
        QObject::connect(app, &QCoreApplication::aboutToQuit, [] { WordWrapCoordinator::flushPreferences(); });
    }
    c.flushTimer->start();
}
