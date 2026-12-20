#pragma once

#include "DocumentController.h" // ProjectId

#include <QObject>
#include <QString>

enum class TrustState { Untrusted, Trusted, BuiltinSample };

struct ProjectIdentity {
    ProjectId id = 0;          // 0 = Scratch / nessun progetto aperto
    QString canonicalRoot;     // percorso canonico assoluto (vuoto se Scratch)
    TrustState trust = TrustState::Untrusted;

    bool isScratch() const { return id == 0 && canonicalRoot.isEmpty(); }
    bool isTrusted() const { return trust == TrustState::Trusted || trust == TrustState::BuiltinSample; }
};

// Proprietario unico del contesto di progetto e della fiducia canonica (docs/ARCHITETTURA.md §2, #4/#5/#6/#25):
// - chiave di fiducia sempre canonica (risolve symlink e slash finali);
// - fiducia legata al singolo progetto: aprire esempi o profili utente non promuove mai il progetto corrente;
// - ProjectId monotono così il cambio/chiusura progetto isola schede, bozze, sessioni, Git, LSP e Run.
class ProjectContext : public QObject {
    Q_OBJECT
public:
    explicit ProjectContext(QObject *parent = nullptr);

    static QString canonicalizeDir(const QString &dirPath);
    static bool isPathInsideDir(const QString &filePath, const QString &canonicalDir);
    static ProjectIdentity scratchIdentity();
    static ProjectIdentity sampleIdentity();

    static bool isDirPersistedTrusted(const QString &dirPath);
    static void persistDirTrust(const QString &dirPath, bool trusted);

    const ProjectIdentity &current() const { return m_current; }
    ProjectId id() const { return m_current.id; }
    QString canonicalRoot() const { return m_current.canonicalRoot; }
    TrustState trustState() const { return m_current.trust; }
    bool isScratch() const { return m_current.isScratch(); }
    bool isTrusted() const { return m_current.isTrusted(); }

    // Apre un progetto (o aggiorna fiducia se già aperto) assegnando un ProjectId fresco al cambio cartella.
    ProjectIdentity openProject(const QString &dirPath, bool explicitTrust = false);
    // Chiude il progetto corrente tornando a Scratch (id = 0, Untrusted).
    void closeProject();
    // Concede fiducia esplicitamente al solo progetto corrente (mai a Scratch).
    void grantTrust(bool persist = true);

signals:
    void projectChanged(const ProjectIdentity &identity);
    void trustChanged(const ProjectIdentity &identity);

private:
    static ProjectId nextProjectId();
    static QString trustKeyV2(const QString &canonicalRoot);
    static QString trustKeyLegacy(const QString &absRoot);

    ProjectIdentity m_current;
};
