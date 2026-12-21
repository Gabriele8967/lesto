#include "WorkspaceRunCoordinator.h"

#include "BottomPanel.h"
#include "ItalianDialogs.h"
#include "LanguageProfile.h"
#include "LatexEditor.h"
#include "LspClient.h"
#include "ProjectContext.h"
#include "RunController.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QSaveFile>
#include <QSettings>
#include <QToolTip>
#include <QtConcurrent/QtConcurrentRun>

WorkspaceRunCoordinator::WorkspaceRunCoordinator(DocumentController *docs,
                                                 ProjectContext *project,
                                                 BottomPanel *bottomPanel,
                                                 QWidget *hostWindow,
                                                 std::function<DocumentRecord *()> activeDocProvider,
                                                 QObject *parent)
    : QObject(parent),
      m_docs(docs),
      m_project(project),
      m_bottomPanel(bottomPanel),
      m_host(hostWindow),
      m_activeDocProvider(std::move(activeDocProvider)),
      m_runner(new RunController(bottomPanel, this)),
      m_lsp(new LspManager(this))
{
    connect(m_lsp, &LspManager::diagnosticsReady, this,
            [this](const QString &absPath, const QVector<EditorDiagnostic> &diags) {
                if (!m_docs)
                    return;
                const DocumentId id = m_docs->findByCanonicalPath(absPath);
                if (DocumentRecord *d = m_docs->record(id); d && d->editor && !d->editor->isLatex())
                    d->editor->setDiagnostics(diags);
            });
    connect(m_lsp, &LspManager::completionReady, this,
            [this](const QString &absPath, quint64 rev, int cursorPos, const QVector<LspCompletionItem> &items) {
                if (!m_docs)
                    return;
                const DocumentId id = m_docs->findByCanonicalPath(absPath);
                if (DocumentRecord *d = m_docs->record(id); d && d->editor)
                    d->editor->mergeLspCompletions(rev, cursorPos, items);
            });
    connect(m_lsp, &LspManager::hoverReady, this,
            [this](const QString &absPath, quint64, const QString &text, const QPoint &globalPos) {
                DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
                if (d && d->editor && d->filePath == absPath)
                    QToolTip::showText(globalPos, text, d->editor);
            });
    connect(m_lsp, &LspManager::definitionReady, this, [this](const QString &targetPath, int line1, int col0) {
        if (QFileInfo::exists(targetPath))
            emit openLocationRequested(targetPath, line1, col0);
    });
    // #23: propaga all'interfaccia grafica il motivo di arresto di un server LSP anomalo
    connect(m_lsp, &LspManager::protocolError, this, [this](const QString &langId, const QString &reason) {
        const QString msg = tr("Server LSP (%1) arrestato: %2").arg(langId, reason);
        emit statusMessage(msg, 8000);
        emit lspWarning(msg);
    });

    m_lspChangeTimer.setSingleShot(true);
    m_lspChangeTimer.setInterval(150);
    connect(&m_lspChangeTimer, &QTimer::timeout, this, [this] {
        const QHash<DocumentId, quint64> pending = m_pendingLspChanges;
        m_pendingLspChanges.clear();
        if (!m_docs)
            return;
        for (auto it = pending.constBegin(); it != pending.constEnd(); ++it) {
            if (DocumentRecord *d = m_docs->record(it.key()))
                notifyLspDidChange(d);
        }
    });
}

bool WorkspaceRunCoordinator::isDocOwnedByActiveProject(const DocumentRecord *doc) const
{
    if (!doc || !m_project)
        return false;
    // N3: una scheda trattenuta appartenente a un altro progetto chiuso/inattivo
    // non può mai usare strumenti, fiducia o server LSP del progetto corrente!
    if (!doc->ownerProjectDir.isEmpty()) {
        return !m_project->isScratch() && doc->ownerProjectId == m_project->id() &&
               doc->ownerProjectDir == m_project->canonicalRoot();
    }
    return true;
}

QString WorkspaceRunCoordinator::effectiveLspRoot(const QString &filePath, const QString &ownerProjDir) const
{
    if (!ownerProjDir.isEmpty())
        return ownerProjDir;
    const QString cur = m_project ? m_project->canonicalRoot() : QString();
    return cur.isEmpty() ? QFileInfo(filePath).absolutePath() : cur;
}

void WorkspaceRunCoordinator::wireEditorLspSignals(DocumentRecord *doc,
                                                   std::function<void(int, int)> latexCtrlClickCb)
{
    if (!doc || !doc->editor)
        return;
    const DocumentId id = doc->id;
    connect(doc->editor, &LatexEditor::lspCompletionRequested, this,
            [this, id](quint64 rev, int cursorPos, int line0, int byteCol) {
                DocumentRecord *d = m_docs ? m_docs->record(id) : nullptr;
                if (!d || !d->editor || d->filePath.isEmpty() || !m_project || !m_project->isTrusted() ||
                    !isDocOwnedByActiveProject(d))
                    return;
                const QString rootDir = effectiveLspRoot(d->filePath, d->ownerProjectDir);
                LspClient *c = m_lsp->existingClientFor(d->languageId, rootDir);
                if (!c || !c->isInitialized())
                    return;
                c->requestCompletion(d->filePath, rev, cursorPos, line0, byteCol, d->editor->text(line0).toUtf8());
            });
    connect(doc->editor, &LatexEditor::hoverRequested, this,
            [this, id](int line0, int byteCol, const QPoint &globalPos) {
                DocumentRecord *d = m_docs ? m_docs->record(id) : nullptr;
                if (!d || !d->editor || d->filePath.isEmpty() || !m_project || !m_project->isTrusted() ||
                    !isDocOwnedByActiveProject(d))
                    return;
                const QString rootDir = effectiveLspRoot(d->filePath, d->ownerProjectDir);
                LspClient *c = m_lsp->existingClientFor(d->languageId, rootDir);
                if (!c || !c->isInitialized())
                    return;
                c->requestHover(d->filePath, d->editor->revision(), line0, byteCol, d->editor->text(line0).toUtf8(),
                                globalPos);
            });
    connect(doc->editor, &LatexEditor::ctrlClicked, this,
            [this, id, latexCb = std::move(latexCtrlClickCb)](int line1, int byteCol) {
                DocumentRecord *d = m_docs ? m_docs->record(id) : nullptr;
                if (!d || !d->editor)
                    return;
                if (d->editor->isLatex()) {
                    if (latexCb)
                        latexCb(line1, byteCol);
                    return;
                }
                if (d->filePath.isEmpty() || !m_project || !m_project->isTrusted() || !isDocOwnedByActiveProject(d))
                    return;
                const QString rootDir = effectiveLspRoot(d->filePath, d->ownerProjectDir);
                LspClient *c = m_lsp->existingClientFor(d->languageId, rootDir);
                if (!c || !c->isInitialized())
                    return;
                c->requestDefinition(d->filePath, d->editor->revision(), line1 - 1, byteCol,
                                     d->editor->text(line1 - 1).toUtf8());
            });
}

void WorkspaceRunCoordinator::ensureLspForDoc(DocumentRecord *doc)
{
    if (!doc || !doc->editor || doc->filePath.isEmpty() || !m_project || !m_project->isTrusted() ||
        !isDocOwnedByActiveProject(doc))
        return;
    const QString rootDir = effectiveLspRoot(doc->filePath, doc->ownerProjectDir);
    LspClient *c = m_lsp->clientFor(doc->languageId, rootDir);
    if (!c)
        return;
    const LanguageProfile *p = LanguageRegistry::instance().findById(doc->languageId);
    const QString lspLang = (p && !p->languageServer.languageId.isEmpty()) ? p->languageServer.languageId : doc->languageId;
    c->didOpen(doc->filePath, lspLang, doc->editor->revision(), doc->editor->utf8Text());
}

void WorkspaceRunCoordinator::notifyLspDidChange(DocumentRecord *doc)
{
    if (!doc || !doc->editor || doc->filePath.isEmpty() || !m_project || !m_project->isTrusted() ||
        !isDocOwnedByActiveProject(doc))
        return;
    const QString rootDir = effectiveLspRoot(doc->filePath, doc->ownerProjectDir);
    if (LspClient *c = m_lsp->existingClientFor(doc->languageId, rootDir))
        c->didChange(doc->filePath, doc->editor->revision(), doc->editor->utf8Text());
}

void WorkspaceRunCoordinator::notifyLspDidSave(DocumentRecord *doc)
{
    if (!doc || doc->filePath.isEmpty())
        return;
    const QString rootDir = effectiveLspRoot(doc->filePath, doc->ownerProjectDir);
    if (LspClient *c = m_lsp->existingClientFor(doc->languageId, rootDir))
        c->didSave(doc->filePath);
}

void WorkspaceRunCoordinator::notifyLspDidClose(const QString &filePath,
                                                const QString &langId,
                                                const QString &ownerProjectDir)
{
    if (filePath.isEmpty())
        return;
    const QString rootDir = effectiveLspRoot(filePath, ownerProjectDir);
    if (LspClient *c = m_lsp->existingClientFor(langId, rootDir))
        c->didClose(filePath);
}

void WorkspaceRunCoordinator::scheduleLspDidChange(DocumentId id, quint64 rev)
{
    if (id == 0)
        return;
    m_pendingLspChanges.insert(id, rev);
    m_lspChangeTimer.start();
}

void WorkspaceRunCoordinator::cancelPendingLspChange(DocumentId id)
{
    m_pendingLspChanges.remove(id);
}

void WorkspaceRunCoordinator::shutdownAllLsp()
{
    m_lspChangeTimer.stop();
    m_pendingLspChanges.clear();
    if (m_lsp)
        m_lsp->shutdownAll();
}

void WorkspaceRunCoordinator::refreshCMakeTargetsAsync()
{
    m_cachedCmakeTargets.clear();
    const QString proj = m_project ? m_project->canonicalRoot() : QString();
    if (!m_project || !m_project->isTrusted() || proj.isEmpty() ||
        !QFileInfo::exists(QDir(proj).filePath(QStringLiteral("CMakeLists.txt"))))
        return;
    auto *watcher = new QFutureWatcher<QStringList>(this);
    connect(watcher, &QFutureWatcher<QStringList>::finished, this, [this, watcher, proj] {
        watcher->deleteLater();
        if (m_project && m_project->canonicalRoot() == proj)
            m_cachedCmakeTargets = watcher->result();
    });
    watcher->setFuture(QtConcurrent::run([proj] {
        QStringList names;
        for (const auto &t : RunController::discoverCMakeTargets(proj, true))
            names << QStringLiteral("CMake: ") + t.name;
        return names;
    }));
}

QStringList WorkspaceRunCoordinator::runTargetsForLanguage(const QString &langId)
{
    QStringList targets;
    const QString projDir = m_project ? m_project->canonicalRoot() : QString();
    if (langId == QLatin1String("c") || langId == QLatin1String("cpp")) {
        targets << QStringLiteral("File corrente");
        if (!projDir.isEmpty()) {
            const auto parsed =
                RunController::parseCMakeFileApiTargets(RunController::cmakeBuildDirForProject(projDir));
            if (!parsed.isEmpty()) {
                for (const auto &ct : parsed)
                    targets << QStringLiteral("CMake: ") + ct.name;
            } else {
                targets.append(m_cachedCmakeTargets);
                refreshCMakeTargetsAsync();
            }
        }
    } else {
        targets = RunController::detectProjectTargets(projDir, langId);
    }
    return targets;
}

QString WorkspaceRunCoordinator::customRunCommandFor(const QString &langId) const
{
    const QString projDir = m_project ? m_project->canonicalRoot() : QString();
    QSettings s;
    const QString key =
        QStringLiteral("runCmd/%1/%2").arg(QString::fromUtf8(projDir.toUtf8().toBase64()), langId);
    return s.value(key).toString();
}

void WorkspaceRunCoordinator::setCustomRunCommandFor(const QString &langId, const QString &cmd)
{
    const QString projDir = m_project ? m_project->canonicalRoot() : QString();
    QSettings s;
    const QString key =
        QStringLiteral("runCmd/%1/%2").arg(QString::fromUtf8(projDir.toUtf8().toBase64()), langId);
    if (cmd.isEmpty())
        s.remove(key);
    else
        s.setValue(key, cmd);
}

QString WorkspaceRunCoordinator::savedRunTargetFor(const QString &langId) const
{
    const QString projDir = m_project ? m_project->canonicalRoot() : QString();
    QSettings s;
    const QString key =
        QStringLiteral("runTarget/%1/%2").arg(QString::fromUtf8(projDir.toUtf8().toBase64()), langId);
    return s.value(key).toString();
}

void WorkspaceRunCoordinator::setSavedRunTargetFor(const QString &langId, const QString &target)
{
    const QString projDir = m_project ? m_project->canonicalRoot() : QString();
    QSettings s;
    const QString key =
        QStringLiteral("runTarget/%1/%2").arg(QString::fromUtf8(projDir.toUtf8().toBase64()), langId);
    s.setValue(key, target);
}

void WorkspaceRunCoordinator::runDocument(DocumentRecord *doc,
                                          const std::function<bool()> &ensureTrustedCb,
                                          const std::function<bool()> &saveDocCb)
{
    if (!doc || !doc->editor)
        return;

    const bool hasProj = m_project && !m_project->isScratch();

    // N3: se la scheda è trattenuta da un altro progetto chiuso/non attivo, NON usare mai strumenti/radice di B!
    // Un file singolo aperto da solo o esterno al progetto attivo ha ownerProjectId == 0 ed esegue
    // in modo isolato nella propria cartella senza ereditare strumenti del progetto.
    if (doc->ownerProjectId != 0 && !isDocOwnedByActiveProject(doc)) {
        const QString msg = tr("«%1» appartiene al progetto «%2» (non attivo): riapri quel progetto per eseguirlo con i suoi strumenti.")
                                .arg(doc->filePath.isEmpty() ? tr("Senza nome") : QFileInfo(doc->filePath).fileName(),
                                     QDir(doc->ownerProjectDir).dirName());
        emit statusMessage(msg, 6000);
        emit lspWarning(msg);
        return;
    }

    const bool inProject =
        !doc->filePath.isEmpty() && hasProj && ProjectContext::isPathInsideDir(doc->filePath, m_project->canonicalRoot());
    if (inProject && !m_project->isTrusted()) {
        if (!ensureTrustedCb || !ensureTrustedCb())
            return;
    }

    if (!doc->filePath.isEmpty() && doc->editor->isModified()) {
        if (m_autoSaveBeforeRun) {
            if (saveDocCb)
                saveDocCb();
        } else {
            const auto ans = ItalianDialogs::askSaveDiscardCancel(
                m_host, tr("Modifiche non salvate"),
                tr("Il file «%1» ha modifiche non salvate. Salvarlo prima di eseguire?")
                    .arg(QFileInfo(doc->filePath).fileName()),
                tr("Esegui senza salvare"));
            if (ans == ItalianDialogs::SaveChoice::Cancel)
                return;
            if (ans == ItalianDialogs::SaveChoice::Save && (!saveDocCb || !saveDocCb()))
                return;
        }
    }

    RunRequest req;
    req.languageId = doc->languageId;
    req.filePath = doc->filePath;
    req.draftId = doc->draftId;
    req.bufferText = doc->editor->utf8Text();
    const bool trusted = m_project && m_project->isTrusted();
    const QString projDir = m_project ? m_project->canonicalRoot() : QString();
    if (doc->filePath.isEmpty()) {
        // #6: un foglio scratch senza nome NON eredita mai comandi personalizzati, bersagli o .venv della cartella!
        req.projectDir.clear();
        req.selectedTarget.clear();
        req.customCommand.clear();
    } else if (inProject && trusted) {
        req.projectDir = projDir;
        req.selectedTarget = doc->runTarget.isEmpty() ? savedRunTargetFor(doc->languageId) : doc->runTarget;
        req.customCommand = customRunCommandFor(doc->languageId);
    } else {
        // File esterno al progetto attivo: esecuzione isolata senza strumenti/comandi del progetto attivo
        req.projectDir.clear();
        req.selectedTarget.clear();
        req.customCommand.clear();
    }

    emit showBottomPanelRequested();
    m_runner->run(req);
}

void WorkspaceRunCoordinator::stopExecution()
{
    if (m_runner && m_runner->isRunning())
        m_runner->stop();
}

void WorkspaceRunCoordinator::promptCustomRunCommandInteractive(DocumentRecord *doc)
{
    if (!doc)
        return;
    bool ok = false;
    const QString cmd = QInputDialog::getText(
        m_host, tr("Comando F5 personalizzato"),
        tr("Comando da eseguire (variabili: {file}, {fileDir}, {projectDir}, {outBinary}; lascia vuoto per ripristinare):"),
        QLineEdit::Normal, customRunCommandFor(doc->languageId), &ok);
    if (ok)
        setCustomRunCommandFor(doc->languageId, cmd.trimmed());
}

QString WorkspaceRunCoordinator::createNewJsonProfileInteractive()
{
    const QString dir = LanguageRegistry::instance().userProfilesDir();
    QDir().mkpath(dir);
    bool ok = false;
    const QString name = QInputDialog::getText(
        m_host, tr("Nuovo profilo linguaggio JSON"),
        tr("Nome del profilo (es. zig, lua, ruby):"), QLineEdit::Normal, QStringLiteral("custom"), &ok);
    if (!ok || name.trimmed().isEmpty())
        return {};
    const QString id = name.trimmed().toLower().replace(' ', '_');
    const QString filePath = QDir(dir).filePath(id + QStringLiteral(".json"));
    if (!QFileInfo::exists(filePath)) {
        const QByteArray sample = QStringLiteral(
                                      "{\n"
                                      "  \"id\": \"%1\",\n"
                                      "  \"label\": \"%2\",\n"
                                      "  \"extensions\": [\".%1\"],\n"
                                      "  \"highlight\": \"%1\",\n"
                                      "  \"keywords\": [\"if\", \"else\", \"while\", \"return\"],\n"
                                      "  \"run\": [{\"program\": \"%1\", \"args\": [\"{file}\"], \"cwd\": \"{fileDir}\"}],\n"
                                      "  \"languageServer\": {\"program\": \"\", \"args\": []}\n"
                                      "}\n")
                                      .arg(id, name.trimmed())
                                      .toUtf8();
        QSaveFile f(filePath);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(sample);
            f.commit();
        }
    }
    LanguageRegistry::instance().reloadUserProfiles();
    return filePath;
}
