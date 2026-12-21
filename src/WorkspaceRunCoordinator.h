#pragma once

#include "DocumentController.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>

class BottomPanel;
class LspManager;
class ProjectContext;
class RunController;
class QWidget;

// Coordinatore dedicato a esecuzione F5, scoperta target CMake File API,
// comandi personalizzati, profili JSON utente e ciclo di vita dei server LSP.
class WorkspaceRunCoordinator : public QObject {
    Q_OBJECT
public:
    WorkspaceRunCoordinator(DocumentController *docs,
                            ProjectContext *project,
                            BottomPanel *bottomPanel,
                            QWidget *hostWindow,
                            std::function<DocumentRecord *()> activeDocProvider,
                            QObject *parent = nullptr);

    RunController *runController() const { return m_runner; }
    LspManager *lspManager() const { return m_lsp; }
    void setAutoSaveBeforeRunForTest(bool on) { m_autoSaveBeforeRun = on; }

    void wireEditorLspSignals(DocumentRecord *doc, std::function<void(int, int)> latexCtrlClickCb);
    void ensureLspForDoc(DocumentRecord *doc);
    void notifyLspDidChange(DocumentRecord *doc);
    void notifyLspDidSave(DocumentRecord *doc);
    void notifyLspDidClose(const QString &filePath, const QString &langId, const QString &ownerProjectDir);
    void scheduleLspDidChange(DocumentId id, quint64 rev);
    void cancelPendingLspChange(DocumentId id);
    void shutdownAllLsp();

    void refreshCMakeTargetsAsync();
    QStringList runTargetsForLanguage(const QString &langId);

    QString customRunCommandFor(const QString &langId) const;
    void setCustomRunCommandFor(const QString &langId, const QString &cmd);
    void promptCustomRunCommandInteractive(DocumentRecord *doc);
    QString savedRunTargetFor(const QString &langId) const;
    void setSavedRunTargetFor(const QString &langId, const QString &target);

    // Esegue il documento corrente (chiedendo fiducia o salvataggio tramite callback se necessario).
    void runDocument(DocumentRecord *doc,
                     const std::function<bool()> &ensureTrustedCb,
                     const std::function<bool()> &saveDocCb);
    void stopExecution();

    // Crea un nuovo profilo JSON in ~/.config/Lesto/languages e restituisce il percorso (o vuoto).
    QString createNewJsonProfileInteractive();

signals:
    void openLocationRequested(const QString &absPath, int line1Based, int col0Based);
    void showBottomPanelRequested();
    void statusMessage(const QString &msg, int timeoutMs);
    void lspWarning(const QString &msg);

private:
    bool isDocOwnedByActiveProject(const DocumentRecord *doc) const;
    QString effectiveLspRoot(const QString &filePath, const QString &ownerProjDir) const;

    DocumentController *m_docs = nullptr;
    ProjectContext *m_project = nullptr;
    BottomPanel *m_bottomPanel = nullptr;
    QWidget *m_host = nullptr;
    std::function<DocumentRecord *()> m_activeDocProvider;

    RunController *m_runner = nullptr;
    LspManager *m_lsp = nullptr;
    QTimer m_lspChangeTimer;
    QHash<DocumentId, quint64> m_pendingLspChanges;
    QStringList m_cachedCmakeTargets;
    bool m_autoSaveBeforeRun = false;
};
