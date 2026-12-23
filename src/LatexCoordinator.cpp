#include "LatexCoordinator.h"
#include "LatexContext.h"

#include "LatexEditor.h"
#include "LatexProject.h"
#include "PdfView.h"
#include "ProjectContext.h"
#include "SyncTex.h"
#include "ThemeManager.h"

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QMessageBox>
#include <QPointer>
#include <QSaveFile>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

LatexCoordinator::LatexCoordinator(DocumentController *docs,
                                   ProjectContext *project,
                                   PdfView *pdf,
                                   QWidget *hostWindow,
                                   std::function<DocumentRecord *()> activeDocProvider,
                                   QObject *parent)
    : QObject(parent),
      m_docs(docs),
      m_project(project),
      m_pdf(pdf),
      m_host(hostWindow),
      m_activeDocProvider(std::move(activeDocProvider)),
      m_preview(new PreviewController(this)),
      m_syncTex(new SyncTexRunner(this))
{
    m_preview->setSourceProvider([this] {
        const QString projDir = m_preview ? m_preview->projectDir() : QString();
        const QString mainRel = m_preview ? m_preview->mainRelPath() : QString();
        if (!projDir.isEmpty() && !mainRel.isEmpty()) {
            const QString mainAbs = QFileInfo(QDir(projDir).filePath(mainRel)).canonicalFilePath();
            if (!mainAbs.isEmpty() && m_docs) {
                if (const DocumentId mainId = m_docs->findByCanonicalPath(mainAbs); mainId != 0) {
                    if (const DocumentRecord *mr = m_docs->record(mainId); mr && mr->editor && mr->loadState == LoadState::Ready)
                        return mr->editor->utf8Text();
                }
            }
            QFile f(QDir(projDir).filePath(mainRel));
            if (f.open(QIODevice::ReadOnly))
                return f.readAll();
        }
        DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
        return (d && d->editor) ? d->editor->utf8Text() : QByteArray();
    });
    m_preview->setMode(savedPreviewMode());
    m_preview->setOverlaysProvider([this] { return openLatexOverlays(); });

    connect(m_preview, &PreviewController::stateChanged, this, &LatexCoordinator::statusChanged);
    connect(m_preview, &PreviewController::resultReady, this, &LatexCoordinator::onCompileResult);
    connect(m_preview, &PreviewController::slowCompilesDetected, this, [this](bool slow) {
        emit slowCompilesDetected(slow, m_preview->debounceMs());
    });

    connect(m_syncTex, &SyncTexRunner::forwardReady, this, [this](const SyncTexForwardResult &r) {
        if (r.ok && m_pdf) {
            m_pdf->highlightPdfRect(r.page1Based, r.pdfPointRect, true);
            emit statusMessage(tr("SyncTeX: pagina %1").arg(r.page1Based), 2500);
        } else if (!r.error.isEmpty()) {
            emit statusMessage(r.error, 3000);
        }
    });
    connect(m_syncTex, &SyncTexRunner::inverseReady, this, [this](const SyncTexInverseResult &r) {
        if (r.ok && QFileInfo::exists(r.absSourcePath)) {
            int line = r.line1Based;
            int col = r.col0Based;
            const QString source = sourceText(r.absSourcePath);
            const int at = SyncTexRunner::locateWord(source, line, m_clickedWord);
            if (at >= 0) {
                const int lineStart = at > 0 ? int(source.lastIndexOf(QLatin1Char('\n'), at - 1)) + 1 : 0;
                line = int(QStringView(source).left(at).count(QLatin1Char('\n'))) + 1;
                col = int(QStringView(source).mid(lineStart, at - lineStart).toUcs4().size());
            }
            emit openLocationRequested(r.absSourcePath, line, col);
            emit statusMessage(tr("%1, riga %2").arg(QFileInfo(r.absSourcePath).fileName()).arg(line), 2500);
        } else if (r.ok) {
            emit statusMessage(tr("Questo testo lo genera LaTeX (indice o bibliografia): non ha una riga nel sorgente."),
                               4000);
        } else if (!r.error.isEmpty()) {
            emit statusMessage(r.error, 3000);
        }
    });

    if (m_pdf) {
        connect(m_pdf, &PdfView::syncTexClicked, this, &LatexCoordinator::syncTexInverseAt);
        connect(m_pdf, &PdfView::revisionShown, this, [this](quint64 rev, double editedAt, double shownAt) {
            m_lastShownRev = rev;
            m_lastVisibleMs = editedAt > 0 ? shownAt - editedAt : -1;
            emit statusChanged();
        });
        connect(m_pdf->verticalScrollBar(), &QScrollBar::valueChanged, this, &LatexCoordinator::statusChanged);
        connect(m_pdf, &PdfView::zoomChanged, this, &LatexCoordinator::statusChanged);
        connect(m_pdf, &PdfView::loadFailed, this, [this](quint64 rev, const QString &err) {
            const ThemePalette &pal = ThemeManager::instance().palette();
            emit errorBannerChanged(tr("Revisione %1: %2").arg(rev).arg(err).toHtmlEscaped(), pal.errorFg);
        });
    }
}

PreviewController::Mode LatexCoordinator::savedPreviewMode()
{
    const QString v = QSettings().value(QStringLiteral("latex/previewMode")).toString();
    if (v == QLatin1String("live"))
        return PreviewController::Mode::Live;
    if (v == QLatin1String("save"))
        return PreviewController::Mode::OnSave;
    return PreviewController::Mode::Manual;
}

void LatexCoordinator::setPreviewMode(PreviewController::Mode mode)
{
    m_preview->setMode(mode);
    QSettings().setValue(QStringLiteral("latex/previewMode"),
                         mode == PreviewController::Mode::Live     ? QStringLiteral("live")
                         : mode == PreviewController::Mode::OnSave ? QStringLiteral("save")
                                                                   : QStringLiteral("manual"));
}

// All'apertura di un documento il PDF viene prodotto una volta. In modalità manuale tornare su una
// scheda modificata non ricompila: lo decide solo l'utente.
bool LatexCoordinator::shouldCompileOnActivate(bool targetChanged) const
{
    if (targetChanged || !m_pdf || !m_pdf->hasDocument())
        return true;
    return m_preview->mode() != PreviewController::Mode::Manual && m_pdf->displayedRevision() != m_targetSourceRev;
}

void LatexCoordinator::setInstanceId(const QString &instanceId)
{
    if (m_preview)
        m_preview->setInstanceId(instanceId);
}

void LatexCoordinator::setSimulatedDelay(int ms)
{
    if (m_preview)
        m_preview->setSimulatedDelayMs(ms);
}

QHash<QString, QByteArray> LatexCoordinator::openLatexOverlays() const
{
    QHash<QString, QByteArray> overlays;
    const QString projDir = m_preview ? m_preview->projectDir() : QString();
    if (projDir.isEmpty() || !m_docs)
        return overlays;
    const QDir dir(projDir);
    DocumentRecord *active = m_activeDocProvider ? m_activeDocProvider() : nullptr;
    for (DocumentId id : m_docs->allDocumentIds()) {
        const DocumentRecord *d = m_docs->record(id);
        if (!d || !d->editor || d->loadState != LoadState::Ready)
            continue;
        if (d->filePath.isEmpty()) {
            if (d == active && d->editor->isLatex())
                overlays.insert(m_preview->mainRelPath(), d->editor->utf8Text());
            continue;
        }
        const QString rel = QDir::cleanPath(dir.relativeFilePath(d->filePath));
        if (!rel.startsWith(QLatin1String("..")))
            overlays.insert(rel, d->editor->utf8Text());
    }
    return overlays;
}

void LatexCoordinator::loadBibKeysForDoc(DocumentRecord *doc)
{
    if (!doc || !doc->editor || doc->filePath.isEmpty())
        return;
    const QString projDir =
        m_preview->projectDir().isEmpty() ? QFileInfo(doc->filePath).absolutePath() : m_preview->projectDir();
    const QString mainRel =
        m_preview->mainRelPath().isEmpty() ? QFileInfo(doc->filePath).fileName() : m_preview->mainRelPath();
    const QHash<QString, QByteArray> overlays = openLatexOverlays();
    auto *watcher = new QFutureWatcher<LatexProjectIndex>(this);
    QPointer<LatexEditor> edGuard(doc->editor);
    connect(watcher, &QFutureWatcher<LatexProjectIndex>::finished, this, [watcher, edGuard] {
        watcher->deleteLater();
        if (!edGuard)
            return;
        const LatexProjectIndex idx = watcher->result();
        edGuard->setBibKeys(idx.bibKeys);
        edGuard->setProjectLabels(idx.labels);
    });
    watcher->setFuture(QtConcurrent::run([projDir, mainRel, overlays] {
        return LatexProject::indexProject(projDir, mainRel, overlays);
    }));
}

void LatexCoordinator::setRememberedMain(const QString &chapterRelPath, const QString &mainRelPath)
{
    const QString proj = m_project ? m_project->canonicalRoot() : QString();
    if (proj.isEmpty() || chapterRelPath.isEmpty() || mainRelPath.isEmpty())
        return;
    QSettings s;
    const QString key = QStringLiteral("latexRoot/%1/%2")
                            .arg(QString::fromUtf8(proj.toUtf8().toBase64()), chapterRelPath);
    s.setValue(key, mainRelPath);
}

void LatexCoordinator::notifyActiveSourceEdited(DocumentRecord *doc)
{
    if (!doc || !doc->editor || !doc->editor->isLatex())
        return;
    const quint64 edRev = doc->editor->revision();
    // #19: mantiene revisione monotona sul target corrente anche passando da capA (rev 30)
    // a capB (rev 2) inclusi dallo stesso documento principale!
    m_targetSourceRev = (edRev > m_targetSourceRev) ? edRev : (m_targetSourceRev + 1);
    m_preview->notifyEdit(m_targetSourceRev);
}

bool LatexCoordinator::isDocTrustedForCompile(const DocumentRecord *doc) const
{
    if (!doc || !doc->editor || !doc->editor->isLatex())
        return false;
    // N8: solo il foglio senza percorso (scratch puro nel target privato) e l'esempio integrato (#5)
    // godono dell'eccezione automatica. Un file con nome NON eredita mai l'eccezione scratch!
    if (doc->filePath.isEmpty() || doc->isBuiltinSample)
        return true;

    // N3: una scheda LaTeX appartenente a un altro progetto (es. trattenuta da A non attendibile
    // dopo il passaggio a B attendibile) NON eredita MAI la fiducia di B!
    if (doc->ownerProjectId != 0) {
        if (m_project && !m_project->isScratch() && doc->ownerProjectId == m_project->id() &&
            doc->ownerProjectDir == m_project->canonicalRoot()) {
            return m_project->isTrusted();
        }
        return !doc->ownerProjectDir.isEmpty() && ProjectContext::isDirPersistedTrusted(doc->ownerProjectDir);
    }

    // File con nome aperto fuori da un progetto (o da CLI senza progetto):
    // richiede fiducia esplicita per la sua cartella (o --trust esplicito sul file).
    if (doc->explicitFileTrusted)
        return true;
    const QString fileDir = ProjectContext::canonicalizeDir(QFileInfo(doc->filePath).absolutePath());
    return !fileDir.isEmpty() && ProjectContext::isDirPersistedTrusted(fileDir);
}

QString LatexCoordinator::baseDirFor(const DocumentRecord *doc) const
{
    if (!doc || doc->filePath.isEmpty())
        return {};
    const QFileInfo fi(doc->filePath);
    const QDir project(m_preview->projectDir());
    if (!m_preview->projectDir().isEmpty() && !m_preview->mainRelPath().isEmpty() &&
        fi.absoluteFilePath().startsWith(project.absolutePath() + '/'))
        return QFileInfo(project.filePath(m_preview->mainRelPath())).absolutePath();
    return fi.absolutePath();
}

void LatexCoordinator::ensureMainPackage(const DocumentRecord *chapter, const QString &package)
{
    if (!chapter || chapter->filePath.isEmpty() || m_preview->projectDir().isEmpty() || m_preview->mainRelPath().isEmpty())
        return;
    const QString path = QDir(m_preview->projectDir()).absoluteFilePath(m_preview->mainRelPath());
    const QString name = QFileInfo(path).fileName();
    if (m_docs->canonicalizePath(path) == chapter->filePath)
        return;
    if (DocumentRecord *open = m_docs->record(m_docs->findByCanonicalPath(m_docs->canonicalizePath(path)))) {
        if (open->loadState == LoadState::Ready && open->editor && !open->editor->isReadOnly() &&
            !LatexContext::usesPackage(open->editor->text(), package) && open->editor->ensurePackage(package))
            emit statusMessage(tr("Aggiunto \\usepackage{%1} a %2").arg(package, name), 10000);
        return;
    }
    // A livello di byte: codifica e fine riga del file non cambiano.
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly))
        return;
    QByteArray bytes = in.readAll();
    in.close();
    const QString source = QString::fromLatin1(bytes);
    const int at = LatexContext::packageInsertPoint(source);
    if (at < 0 || LatexContext::usesPackage(source, package))
        return;
    bytes.insert(at, (bytes.contains("\r\n") ? "\r\n" : "\n") + ("\\usepackage{" + package.toUtf8() + "}"));
    QSaveFile out(path);
    const bool ok = out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
    emit statusMessage(ok ? tr("Aggiunto \\usepackage{%1} a %2").arg(package, name)
                          : tr("Aggiungi \\usepackage{%1} a %2: il file non è scrivibile").arg(package, name),
                       10000);
}

void LatexCoordinator::configureProjectForDoc(DocumentRecord *doc, bool interactiveAmbiguity)
{
    if (!doc || !doc->editor || !doc->editor->isLatex())
        return;

    auto onTargetSwitched = [this](const QString &projDir, const QString &mainRel) {
        // N5: annulla esplicitamente eventuale esportazione pendente del vecchio target!
        m_pendingExport.reset();
        // #19: invalida il PDF del vecchio target così un errore immediato sul nuovo target
        // non mostra mai il vecchio PDF come "Ultima versione valida"!
        if (m_pdf)
            m_pdf->clearDocument();
        m_displayedPdfPath.clear();
        m_lastShownRev = 0;
        m_lastFailed = false;
        m_targetSourceRev = 0;
        m_preview->setProject(projDir, mainRel);
    };

    if (doc->filePath.isEmpty()) {
        const QString scratchDir =
            QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/lesto/scratch");
        QDir().mkpath(scratchDir);
        const QString scratchRel = doc->draftId + QStringLiteral(".tex");
        const bool changed = (m_preview->projectDir() != scratchDir || m_preview->mainRelPath() != scratchRel);
        if (changed)
            onTargetSwitched(scratchDir, scratchRel);
        // N8 (d2.sh / c3.sh): abilita sempre il target privato del foglio scratch indipendentemente dalla fiducia!
        m_preview->setEnabled(true);
        const quint64 edRev = doc->editor->revision();
        if (changed)
            m_targetSourceRev = edRev;
        if (shouldCompileOnActivate(changed)) {
            m_targetSourceRev = qMax(m_targetSourceRev, edRev);
            m_preview->notifyEdit(m_targetSourceRev);
            m_preview->requestDraftNow();
        }
        return;
    }

    const QFileInfo fi(doc->filePath);
    const QString curProj = m_project ? m_project->canonicalRoot() : QString();
    const QString projDir =
        (!curProj.isEmpty() && fi.absoluteFilePath().startsWith(QDir(curProj).absolutePath() + '/'))
            ? curProj
            : fi.absolutePath();
    const QString relChapter = QDir::cleanPath(QDir(projDir).relativeFilePath(fi.absoluteFilePath()));

    QSettings s;
    const QString key = QStringLiteral("latexRoot/%1/%2")
                            .arg(QString::fromUtf8(projDir.toUtf8().toBase64()), relChapter);
    const QString remembered = s.value(key).toString();

    const LatexRootResolution res = LatexProject::resolveMainDocument(projDir, fi.absoluteFilePath(), remembered);
    QString chosenMain = res.mainRelPath;

    if (res.needsUserChoice && interactiveAmbiguity && res.candidateRoots.size() > 1) {
        bool ok = false;
        const QString picked = QInputDialog::getItem(
            m_host, tr("Scegli il documento principale"),
            tr("Più documenti includono «%1».\nQuale documento principale compilare? (La scelta verrà ricordata)")
                .arg(relChapter),
            res.candidateRoots, 0, false, &ok);
        if (ok && !picked.isEmpty()) {
            chosenMain = picked;
            s.setValue(key, chosenMain);
        }
    }

    const bool allowed = isDocTrustedForCompile(doc);
    const bool targetChanged = (m_preview->projectDir() != projDir || m_preview->mainRelPath() != chosenMain);
    if (targetChanged)
        onTargetSwitched(projDir, chosenMain);
    m_preview->setEnabled(allowed);
    if (!allowed)
        return;
    loadBibKeysForDoc(doc);
    const quint64 edRev = doc->editor->revision();
    if (targetChanged)
        m_targetSourceRev = edRev;
    if (shouldCompileOnActivate(targetChanged)) {
        m_targetSourceRev = qMax(m_targetSourceRev, edRev);
        m_preview->notifyEdit(m_targetSourceRev);
        m_preview->requestDraftNow();
    }
}

void LatexCoordinator::chooseMainDocumentInteractive(DocumentRecord *doc)
{
    if (!doc || doc->filePath.isEmpty())
        return;
    const QString projDir =
        m_preview->projectDir().isEmpty() ? QFileInfo(doc->filePath).absolutePath() : m_preview->projectDir();
    const QString picked = QFileDialog::getOpenFileName(
        m_host, tr("Scegli documento principale LaTeX"), projDir, tr("LaTeX (*.tex)"));
    if (picked.isEmpty())
        return;
    const QString relMain = QDir::cleanPath(QDir(projDir).relativeFilePath(picked));
    const QString relChap = QDir::cleanPath(QDir(projDir).relativeFilePath(doc->filePath));
    setRememberedMain(relChap, relMain);
    m_pendingExport.reset();
    if (m_pdf)
        m_pdf->clearDocument();
    m_displayedPdfPath.clear();
    m_lastShownRev = 0;
    m_lastFailed = false;
    m_targetSourceRev = doc->editor ? doc->editor->revision() : 0;
    m_preview->setProject(projDir, relMain);
    loadBibKeysForDoc(doc);
    m_preview->notifyEdit(m_targetSourceRev);
    m_preview->requestDraftNow();
}

bool LatexCoordinator::isSyncTexMapStale() const
{
    const DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
    if (!d || !d->editor || !d->editor->isLatex() || !m_pdf || !m_pdf->hasDocument())
        return false;
    const quint64 expectedRev = (m_targetSourceRev > 0) ? m_targetSourceRev : d->editor->revision();
    return m_pdf->displayedRevision() != expectedRev;
}

void LatexCoordinator::syncTexForwardAt(int line1Based, int col0Based, bool isAutomatic)
{
    DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
    if (!d || !d->editor || !d->editor->isLatex() || d->filePath.isEmpty() || m_displayedPdfPath.isEmpty())
        return;
    if (isAutomatic && m_pdf && m_pdf->manualScrollActive())
        return;
    if (isSyncTexMapStale()) {
        emit statusChanged();
        emit statusMessage(
            tr("La mappa SyncTeX si riferisce alla revisione precedente: aggiorna per precisione esatta."), 4000);
    }
    m_syncTex->forwardSearch(m_preview->projectDir(), m_preview->mirrorSrcDir(),
                             m_displayedPdfPath, d->filePath, line1Based, col0Based);
}

QString LatexCoordinator::sourceText(const QString &path) const
{
    // Il testo aperto nell'editor vale più di quello su disco: può avere modifiche non salvate.
    if (const DocumentRecord *open = m_docs->record(m_docs->findByCanonicalPath(m_docs->canonicalizePath(path)));
        open && open->loadState == LoadState::Ready && open->editor)
        return open->editor->text();
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

void LatexCoordinator::syncTexInverseAt(int page1Based, double xPt, double yPt, const PdfWordContext &word)
{
    m_clickedWord = word;
    if (m_displayedPdfPath.isEmpty())
        return;
    if (isSyncTexMapStale()) {
        emit statusChanged();
        emit statusMessage(
            tr("Mappa SyncTeX riferita alla revisione precedente: puoi aggiornarla dalla barra del PDF."), 4000);
    }
    m_syncTex->inverseSearch(m_preview->projectDir(), m_preview->mirrorSrcDir(),
                             m_displayedPdfPath, page1Based, xPt, yPt);
}

QString LatexCoordinator::ensureSampleFilesPrepared()
{
    const QString dest = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/esempio");
    QString src = QStringLiteral(LESTO_SOURCE_SAMPLES_DIR);
    if (!QFileInfo::exists(src + QStringLiteral("/dimostrazione.tex")))
        src = QStringLiteral(LESTO_INSTALLED_SAMPLES_DIR);
    QDir().mkpath(dest);
    for (const QString &f : {QStringLiteral("dimostrazione.tex"), QStringLiteral("riferimenti.bib")}) {
        if (!QFileInfo::exists(dest + '/' + f))
            QFile::copy(src + '/' + f, dest + '/' + f);
        QFile(dest + '/' + f).setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup |
                                             QFileDevice::ReadOther);
    }
    return dest + QStringLiteral("/dimostrazione.tex");
}

void LatexCoordinator::onCompileResult(const CompileResult &r)
{
    const ThemePalette &pal = ThemeManager::instance().palette();
    m_lastResult = r;
    emit logUpdated(r.log);

    DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
    LatexEditor *ed = d ? d->editor.data() : nullptr;

    if (r.ok) {
        m_lastFailed = false;
        m_displayedPdfPath = r.pdfPath;
        if (m_pdf)
            m_pdf->showRevision(r.pdfPath, r.rev, r.editedAt, r.targetGen);
        if (ed)
            ed->clearErrors();
        m_errorLine = 0;
        m_errorFile.clear();
        if (r.summary.undefinedReferences) {
            m_errorIsWarning = true;
            const QString msg =
                r.kind == CompileResult::Draft
                    ? tr("Riferimenti o numeri di pagina da aggiornare: premi F5 per la compilazione completa.")
                    : tr("Riferimenti irrisolti nel documento: controlla etichette e citazioni.");
            emit errorBannerChanged(msg.toHtmlEscaped(), pal.warningFg);
        } else {
            m_errorIsWarning = false;
            emit errorBannerChanged({}, pal.errorFg);
        }
    } else {
        m_lastFailed = true;
        m_errorIsWarning = false;
        QString text;
        m_errorLine = 0;
        m_errorFile.clear();
        if (!r.summary.errors.isEmpty()) {
            const LatexMessage &e = r.summary.errors.first();
            m_errorFile = e.file.isEmpty() ? m_preview->mainRelPath() : QDir::cleanPath(e.file);
            // Un file trovato dalla radice del progetto ha il percorso della copia privata compilata.
            if (const QString mirror = m_preview->mirrorSrcDir() + QLatin1Char('/'); m_errorFile.startsWith(mirror))
                m_errorFile = m_errorFile.mid(mirror.size());
            m_errorLine = e.line;
            text = e.line > 0 ? tr("%1, riga %2: %3").arg(m_errorFile).arg(e.line).arg(e.message) : e.message;
            const bool sameFile = d && !d->filePath.isEmpty() &&
                                  (QFileInfo(d->filePath).fileName() == QFileInfo(m_errorFile).fileName());
            if (ed && m_errorLine > 0 && (sameFile || e.file.isEmpty()))
                ed->showError(m_errorLine, e.message);
        } else {
            text = r.failure.isEmpty() ? tr("Compilazione non riuscita") : r.failure;
        }
        const QString html = m_errorLine > 0
                                 ? QStringLiteral("<a href=\"#\" style=\"color:%1\">%2</a>")
                                       .arg(pal.errorFg.name(), text.toHtmlEscaped())
                                 : text.toHtmlEscaped();
        emit errorBannerChanged(html, pal.errorFg);
        if (m_pdf && !m_pdf->hasDocument())
            m_pdf->setPlaceholder(tr("Nessun PDF ancora prodotto.\n\n%1").arg(text));
    }

    // N5: soddisfa l'esportazione SOLO se il risultato Full corrisponde esattamente a requestId, targetGen e documento!
    if (r.kind == CompileResult::Full && m_pendingExport.has_value()) {
        if (r.requestId == m_pendingExport->requestId && r.targetGen == m_pendingExport->targetGen &&
            r.projectDir == m_pendingExport->projectDir && r.mainRelPath == m_pendingExport->mainRelPath) {
            finishExport(r);
        }
    }
    emit statusChanged();
}

void LatexCoordinator::handleErrorLinkClicked()
{
    const QString projDir = m_project ? m_project->canonicalRoot() : QString();
    if (!m_errorFile.isEmpty() && !projDir.isEmpty()) {
        // I percorsi del log partono dalla cartella del documento principale, altrimenti dalla radice del progetto.
        QStringList bases{projDir};
        if (m_preview && !m_preview->mainRelPath().isEmpty())
            bases.prepend(QFileInfo(QDir(projDir).filePath(m_preview->mainRelPath())).absolutePath());
        for (const QString &base : std::as_const(bases)) {
            const QString target = QDir(base).filePath(m_errorFile);
            if (QFileInfo::exists(target)) {
                emit openLocationRequested(target, m_errorLine, 0);
                return;
            }
        }
    }
    DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
    if (d && d->editor && m_errorLine > 0)
        d->editor->goToLine(m_errorLine);
}

QColor LatexCoordinator::currentErrorColor() const
{
    const ThemePalette &pal = ThemeManager::instance().palette();
    return m_errorIsWarning ? pal.warningFg : pal.errorFg;
}

LatexStatusView LatexCoordinator::statusSummary() const
{
    const ThemePalette &pal = ThemeManager::instance().palette();
    LatexStatusView v;
    v.chipColor = pal.fgMuted;

    const quint64 shown = m_pdf ? m_pdf->displayedRevision() : 0;
    const bool hasPdf = m_pdf && m_pdf->hasDocument();
    const DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
    const quint64 edRev = (m_targetSourceRev > 0) ? m_targetSourceRev : ((d && d->editor) ? d->editor->revision() : 0);

    QString text;
    if (!m_preview->isEnabled()) {
        text = tr("Compilazione disattivata");
    } else if (m_preview->state() == PreviewController::State::Compiling) {
        text = tr("In compilazione");
        v.chipColor = pal.accentText;
    } else if (m_lastFailed && m_preview->newestDeliveredRev() == edRev) {
        text = hasPdf ? tr("Ultima versione valida") : tr("Errore di compilazione");
        v.chipColor = pal.errorFg;
    } else if (hasPdf && shown == edRev && !m_pdf->pendingRevision()) {
        text = tr("PDF aggiornato");
        v.chipColor = pal.successFg;
    } else if (m_preview->mode() == PreviewController::Mode::Manual) {
        text = tr("Da ricompilare (F5)");
    } else {
        text = tr("Bozza");
    }
    v.chipText = QStringLiteral("● ") + text;

    QStringList info;
    if (hasPdf) {
        info << tr("pag. %1/%2").arg(m_pdf->currentPage() + 1).arg(m_pdf->pageCount());
        info << tr("zoom %1%").arg(qRound(m_pdf->zoomFactor() * 100));
        info << tr("rev. %1").arg(shown);
    }
    v.pdfInfoText = info.join(QStringLiteral(" · "));
    v.syncTexStale = isSyncTexMapStale() && m_preview->state() == PreviewController::State::Idle &&
                     m_preview->mode() == PreviewController::Mode::OnSave;
    return v;
}

QString LatexCoordinator::detailsTooltip() const
{
    const CompileResult &r = m_lastResult;
    if (r.rev == 0 && r.command.isEmpty())
        return tr("Nessuna compilazione ancora.");
    QString t = tr("Revisione %1 (%2), %3\n")
                    .arg(r.rev)
                    .arg(r.kind == CompileResult::Full ? tr("completa") : tr("anteprima"))
                    .arg(r.ok ? tr("riuscita") : tr("non riuscita"));
    t += tr("Motore: %1\nPausa: %2 ms · coda: %3 ms · copia privata: %4 ms\n")
             .arg(r.engine)
             .arg(qRound(r.requestedAt - r.editedAt))
             .arg(qRound(r.startedAt - r.requestedAt))
             .arg(qRound(r.syncMs));
    if (r.simulatedMs > 0)
        t += tr("Ritardo simulato: %1 ms\n").arg(qRound(r.simulatedMs));
    t += tr("Compilazione: %1 ms · lettura log e PDF: %2 ms\n").arg(qRound(r.compileMs)).arg(qRound(r.postMs));
    if (m_lastVisibleMs >= 0)
        t += tr("Ultimo tasto → pagina visibile: %1 ms\n").arg(qRound(m_lastVisibleMs));
    t += tr("Comando: %1\nCartella privata: %2").arg(r.command, m_preview->cacheDir());
    return t;
}

void LatexCoordinator::exportPdf()
{
    DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
    if (!d || !d->editor || !d->editor->isLatex())
        return;
    // N3 / fiducia file con nome: non esportare mai un documento LaTeX non attendibile!
    if (!isDocTrustedForCompile(d))
        return;
    if (m_preview->projectDir().isEmpty() || !m_preview->isEnabled())
        configureProjectForDoc(d, false);
    PendingExport pe;
    pe.requestId = m_nextExportId++;
    pe.targetGen = m_preview->targetGen();
    pe.projectDir = m_preview->projectDir();
    pe.mainRelPath = m_preview->mainRelPath();
    pe.requestedRev = m_targetSourceRev;
    m_pendingExport = pe;
    m_preview->requestFull(pe.requestId);
}

// PDF già salvati con «Salva PDF»: per questi non serve più chiedere conferma.
static const QString kSavedPdfsKey = QStringLiteral("latex/savedPdfs");

static QStringList savedPdfPaths()
{
    return QSettings().value(kSavedPdfsKey).toStringList();
}

static void rememberSavedPdf(const QString &path)
{
    QStringList paths = savedPdfPaths();
    if (paths.value(0) == path)
        return;
    paths.removeAll(path);
    paths.prepend(path);
    QSettings().setValue(kSavedPdfsKey, QStringList(paths.mid(0, 200)));
}

void LatexCoordinator::savePdfBesideSource()
{
    DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
    if (d) {
        if (!d->editor || !d->editor->isLatex())
            return;
        if (!isDocTrustedForCompile(d))
            return;
        if (d->filePath.isEmpty()) {
            exportPdf();
            return;
        }
        if (m_preview->projectDir().isEmpty() || !m_preview->isEnabled())
            configureProjectForDoc(d, false);
    } else if (!m_preview || !m_preview->isEnabled() || m_preview->projectDir().isEmpty() ||
               m_preview->mainRelPath().isEmpty()) {
        return;
    }
    const QString mainPath = (!m_preview->projectDir().isEmpty() && !m_preview->mainRelPath().isEmpty())
                                 ? QDir(m_preview->projectDir()).filePath(m_preview->mainRelPath())
                                 : (d ? d->filePath : QString());
    if (mainPath.isEmpty())
        return;
    const QFileInfo fi(mainPath);
    const QString target = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".pdf");
    if (QFileInfo::exists(target) && !savedPdfPaths().contains(target)) {
        const bool replace =
            m_askReplace ? m_askReplace(target)
                         : QMessageBox::question(m_host, tr("Sostituire il PDF?"),
                                                 tr("%1 esiste già e non è stato salvato da Lesto. Sostituirlo?")
                                                     .arg(QDir::toNativeSeparators(target)),
                                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
        if (!replace)
            return;
    }
    PendingExport pe;
    pe.requestId = m_nextExportId++;
    pe.targetGen = m_preview->targetGen();
    pe.projectDir = m_preview->projectDir();
    pe.mainRelPath = m_preview->mainRelPath();
    pe.requestedRev = m_targetSourceRev;
    pe.directTargetPath = target;
    m_pendingExport = pe;
    m_preview->requestFull(pe.requestId);
    emit statusMessage(tr("Compilazione e salvataggio PDF in %1…").arg(pe.directTargetPath), 4000);
}

void LatexCoordinator::finishExport(const CompileResult &r)
{
    const QString directTarget = m_pendingExport ? m_pendingExport->directTargetPath : QString();
    m_pendingExport.reset();
    if (!r.ok) {
        if (m_exportPathOverride.isEmpty())
            QMessageBox::warning(m_host, tr("Esportazione non riuscita"),
                                 tr("La compilazione completa non è riuscita: %1").arg(r.failure));
        return;
    }
    QString target = !m_exportPathOverride.isEmpty() ? m_exportPathOverride : directTarget;
    if (target.isEmpty()) {
        DocumentRecord *d = m_activeDocProvider ? m_activeDocProvider() : nullptr;
        const QString p = d ? d->filePath : QString();
        const QFileInfo fi(p.isEmpty() ? QStringLiteral("documento.tex") : p);
        target = QFileDialog::getSaveFileName(
            m_host, tr("Esporta PDF"), fi.absolutePath() + '/' + fi.completeBaseName() + ".pdf", tr("PDF (*.pdf)"));
        if (target.isEmpty())
            return;
    }
    QFile src(r.pdfPath);
    QSaveFile dst(target);
    if (!src.open(QIODevice::ReadOnly) || !dst.open(QIODevice::WriteOnly) || dst.write(src.readAll()) < 0 ||
        !dst.commit()) {
        QMessageBox::warning(m_host, tr("Esportazione non riuscita"), tr("Impossibile scrivere %1").arg(target));
        return;
    }
    if (!directTarget.isEmpty()) {
        rememberSavedPdf(target);
        emit statusMessage(r.rev == m_targetSourceRev
                               ? tr("PDF salvato in %1").arg(target)
                               : tr("PDF salvato in %1, senza le modifiche fatte durante la compilazione").arg(target),
                           5000);
        return;
    }
    const quint64 curRev = m_targetSourceRev;
    if (r.rev != curRev && m_exportPathOverride.isEmpty())
        QMessageBox::information(
            m_host, tr("PDF esportato"),
            tr("Il testo è cambiato durante la preparazione: il PDF esportato corrisponde alla "
               "revisione %1, non alle modifiche successive.")
                .arg(r.rev));
    emit statusMessage(tr("PDF esportato in %1").arg(target), 5000);
}
