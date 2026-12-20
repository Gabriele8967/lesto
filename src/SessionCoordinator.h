#pragma once

#include "DocumentController.h"
#include "SessionManager.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

class ProjectContext;

// Coordinatore dedicato alla persistenza di sessione per (progetto, finestra) (#25)
// e all'ordinamento MRU delle schede aperte.
class SessionCoordinator : public QObject {
    Q_OBJECT
public:
    SessionCoordinator(QString instanceId,
                       DocumentController *docs,
                       ProjectContext *project,
                       QObject *parent = nullptr);
    ~SessionCoordinator() override;

    void schedulePersist();
    void stopPending();

    void persistNow(const QVector<DocumentId> &visualOrderIds,
                    DocumentId activeId,
                    bool sidebarVisible,
                    int viewMode,
                    const QStringList &expandedFolders,
                    int pdfPage,
                    double pdfZoom,
                    bool pdfFitWidth,
                    const QString &latexMainFile);

    ProjectSessionState loadForProject(const QString &projectDir) const;

    // Ordine MRU (Ctrl+Tab / Ctrl+Shift+Tab) basato su DocumentId stabile.
    void recordMru(DocumentId id);
    void removeMru(DocumentId id);
    DocumentId nextMru(DocumentId currentId, bool reverse);

signals:
    void persistRequested();

private:
    QString m_instanceId;
    DocumentController *m_docs = nullptr;
    ProjectContext *m_project = nullptr;
    QTimer m_timer;
    QVector<DocumentId> m_mruOrder;
};
