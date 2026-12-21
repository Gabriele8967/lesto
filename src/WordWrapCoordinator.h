#pragma once

#include "DocumentController.h"

#include <QObject>
#include <QString>

#include <functional>

class LatexEditor;
class QAction;
class QMenu;

// Coordinatore dedicato all'a capo automatico (Alt+Z):
// - gestisce l'azione di menu "A capo automatico" sincronizzata con la scheda attiva;
// - ricorda la preferenza per linguaggio con scrittura differita su QSettings (zero fsync bloccanti su Alt+Z).
class WordWrapCoordinator : public QObject {
    Q_OBJECT
public:
    explicit WordWrapCoordinator(std::function<LatexEditor *()> activeEditorProvider, QObject *parent = nullptr);

    QAction *attachMenuAction(QMenu *viewMenu);
    QAction *action() const { return m_action; }
    void syncForDocument(const DocumentRecord *doc);

    static bool defaultForLanguage(const QString &langId);
    static bool savedForLanguage(const QString &langId);
    static void setSavedForLanguage(const QString &langId, bool enabled);
    static void flushPreferences();

private:
    std::function<LatexEditor *()> m_activeEditor;
    QAction *m_action = nullptr;
};
