#include "SessionCoordinator.h"

#include "LatexEditor.h"
#include "PdfDocumentTab.h"
#include "ProjectContext.h"

SessionCoordinator::SessionCoordinator(QString instanceId,
                                       DocumentController *docs,
                                       ProjectContext *project,
                                       QObject *parent)
    : QObject(parent),
      m_instanceId(std::move(instanceId)),
      m_docs(docs),
      m_project(project)
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(800);
    connect(&m_timer, &QTimer::timeout, this, &SessionCoordinator::persistRequested);
}

SessionCoordinator::~SessionCoordinator()
{
    m_timer.stop();
}

void SessionCoordinator::schedulePersist()
{
    if (m_project && !m_project->isScratch())
        m_timer.start();
}

void SessionCoordinator::stopPending()
{
    m_timer.stop();
}

void SessionCoordinator::persistNow(const QVector<DocumentId> &visualOrderIds,
                                    DocumentId activeId,
                                    bool sidebarVisible,
                                    int viewMode,
                                    const QStringList &expandedFolders,
                                    int pdfPage,
                                    double pdfZoom,
                                    bool pdfFitWidth,
                                    const QString &latexMainFile)
{
    m_timer.stop();
    if (!m_project || m_project->isScratch() || !m_docs)
        return;

    const ProjectId curProjId = m_project->id();
    ProjectSessionState st;
    st.projectDir = m_project->canonicalRoot();
    st.activeTabIndex = 0;
    st.sidebarVisible = sidebarVisible;
    st.viewMode = viewMode;
    st.expandedFolders = expandedFolders;
    st.pdfPage = pdfPage;
    st.pdfZoom = pdfZoom;
    st.pdfFitWidth = pdfFitWidth;
    st.latexMainFile = latexMainFile;

    for (DocumentId id : visualOrderIds) {
        const DocumentRecord *d = m_docs->record(id);
        if (!d)
            continue;
        // #25: salva nella sessione del progetto SOLO i documenti di questo progetto (ProjectId stabile)!
        if (curProjId != 0 && d->ownerProjectId != curProjId)
            continue;
        if (id == activeId) {
            st.activeTabIndex = st.tabs.size();
            st.activeTabPath = d->filePath;
            st.activeTabDraftId = d->draftId;
        }
        TabSessionState ts;
        ts.filePath = d->filePath;
        ts.draftId = d->draftId;
        ts.languageId = d->languageId;
        ts.isPreview = d->isPreview;
        if (d->editor) {
            d->editor->getCursorPosition(&ts.cursorLine, &ts.cursorCol);
        } else if (auto *pdfTab = qobject_cast<PdfDocumentTab *>(d->customWidget.data())) {
            ts.pdfPage = pdfTab->currentPage();
            ts.pdfZoom = pdfTab->zoomFactor();
            ts.pdfFitWidth = pdfTab->fitWidth();
        }
        st.tabs.push_back(ts);
    }

    // #25: salva sessione per (progetto, finestra) + puntatore `latest`
    SessionManager::saveProjectSession(st, m_instanceId);
}

ProjectSessionState SessionCoordinator::loadForProject(const QString &projectDir) const
{
    return SessionManager::loadProjectSession(projectDir, m_instanceId);
}

void SessionCoordinator::recordMru(DocumentId id)
{
    if (id == 0)
        return;
    m_mruOrder.removeAll(id);
    m_mruOrder.prepend(id);
}

void SessionCoordinator::removeMru(DocumentId id)
{
    m_mruOrder.removeAll(id);
}

DocumentId SessionCoordinator::nextMru(DocumentId currentId, bool reverse)
{
    if (!m_docs)
        return 0;
    const QVector<DocumentId> all = m_docs->allDocumentIds();
    if (all.size() < 2)
        return 0;

    QVector<DocumentId> valid;
    valid.reserve(all.size());
    for (DocumentId id : m_mruOrder)
        if (m_docs->record(id))
            valid.push_back(id);
    for (DocumentId id : all)
        if (!valid.contains(id))
            valid.push_back(id);
    m_mruOrder = valid;

    int idx = m_mruOrder.indexOf(currentId);
    if (idx < 0)
        idx = 0;
    const int next = reverse ? (idx - 1 + m_mruOrder.size()) % m_mruOrder.size()
                             : (idx + 1) % m_mruOrder.size();
    return m_mruOrder.at(next);
}
