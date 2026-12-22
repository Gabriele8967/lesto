#include "FocusCoordinator.h"

#include "FindReplaceBar.h"
#include "FormulaLibrary.h"
#include "FormulaPalette.h"
#include "LanguageProfile.h"
#include "LanguageSelector.h"
#include "LatexCoordinator.h"
#include "LatexEditor.h"
#include "PdfDocumentTab.h"
#include "PdfView.h"
#include "PreviewController.h"
#include "QuickOpenDialog.h"
#include "WorkspaceRunCoordinator.h"

#include <QApplication>
#include <QDialog>
#include <QPoint>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

FocusCoordinator::FocusCoordinator(QWidget *hostWindow,
                                   QWidget *editorArea,
                                   QVBoxLayout *editorAreaLayout,
                                   Callbacks cb,
                                   QObject *parent)
    : QObject(parent),
      m_host(hostWindow),
      m_editorArea(editorArea),
      m_editorAreaLayout(editorAreaLayout),
      m_cb(std::move(cb))
{
}

LatexEditor *FocusCoordinator::activeEditor() const
{
    DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
    return d ? d->editor.data() : nullptr;
}

PdfDocumentTab *FocusCoordinator::activePdfTab() const
{
    DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
    return d ? qobject_cast<PdfDocumentTab *>(d->customWidget.data()) : nullptr;
}

void FocusCoordinator::restoreEditorFocus()
{
    auto doRestore = [this] {
        if (QApplication::activeModalWidget() || QApplication::activePopupWidget())
            return;
        if (!m_host || !m_host->isVisible())
            return;
        m_host->activateWindow();
        m_host->raise();
        if (LatexEditor *ed = activeEditor()) {
            ed->setFocus(Qt::OtherFocusReason);
            ed->SendScintilla(QsciScintillaBase::SCI_SETFOCUS, 1);
        } else if (PdfDocumentTab *pt = activePdfTab(); pt && pt->pdfView()) {
            pt->pdfView()->setFocus(Qt::OtherFocusReason);
        }
    };
    doRestore();
    QTimer::singleShot(0, this, doRestore);
}

FindReplaceBar *FocusCoordinator::ensureFindBar()
{
    if (!m_findBar) {
        m_findBar = new FindReplaceBar(m_editorArea);
        connect(m_findBar, &FindReplaceBar::closed, this, &FocusCoordinator::restoreEditorFocus);
        if (m_editorAreaLayout)
            m_editorAreaLayout->insertWidget(0, m_findBar);
    }
    return m_findBar;
}

void FocusCoordinator::syncFindBarForDocument(DocumentRecord *doc)
{
    if (!m_findBar)
        return;
    if (doc && doc->editor)
        m_findBar->attachEditor(doc->editor.data());
    else
        m_findBar->closeBar();
}

void FocusCoordinator::openFindBar(bool replaceMode)
{
    if (PdfDocumentTab *pt = activePdfTab()) {
        pt->openSearchBar();
        return;
    }
    if (DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
        d && d->loadState == LoadState::Ready && d->editor) {
        ensureFindBar()->openForEditor(d->editor.data(), replaceMode && !d->editor->isReadOnly());
    }
}

void FocusCoordinator::findNext()
{
    if (PdfDocumentTab *pt = activePdfTab()) {
        pt->findNext();
        return;
    }
    if (LatexEditor *ed = activeEditor()) {
        ensureFindBar()->attachEditor(ed);
        m_findBar->findNext();
    }
}

void FocusCoordinator::findPrevious()
{
    if (PdfDocumentTab *pt = activePdfTab()) {
        pt->findPrevious();
        return;
    }
    if (LatexEditor *ed = activeEditor()) {
        ensureFindBar()->attachEditor(ed);
        m_findBar->findPrevious();
    }
}

void FocusCoordinator::openGotoLineDialog()
{
    if (PdfDocumentTab *pt = activePdfTab()) {
        pt->focusPageJump();
        return;
    }
    if (DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
        d && d->loadState == LoadState::Ready && d->editor) {
        GotoLineDialog(d->editor.data(), m_host).exec();
        restoreEditorFocus();
    }
}

void FocusCoordinator::openQuickOpen()
{
    const QString projDir = m_cb.projectDir ? m_cb.projectDir() : QString();
    if (projDir.isEmpty())
        return;
    if (!m_quickOpen) {
        m_quickOpen = new QuickOpenDialog(m_host);
        connect(m_quickOpen, &QuickOpenDialog::fileChosen, this, [this](const QString &p) {
            if (m_cb.openFile)
                m_cb.openFile(p, false, false);
        });
        connect(m_quickOpen, &QDialog::finished, this, [this](int) { restoreEditorFocus(); });
    }
    if (m_host)
        m_quickOpen->move(m_host->mapToGlobal(QPoint((m_host->width() - m_quickOpen->width()) / 2, 56)));
    m_quickOpen->openForProject(projDir);
}

void FocusCoordinator::openFormulaPalette()
{
    LatexEditor *ed = activeEditor();
    if (!ed || !ed->isLatex() || ed->isReadOnly()) {
        if (m_cb.statusMessage)
            m_cb.statusMessage(tr("Le formule si inseriscono nei documenti LaTeX."), 4000);
        return;
    }
    if (!m_formulas) {
        m_formulas = new FormulaPalette(m_host);
        connect(m_formulas, &FormulaPalette::formulaChosen, this, [this](const CompletionEntry &entry) {
            if (LatexEditor *target = activeEditor())
                target->insertFormula(entry);
        });
        connect(m_formulas, &FormulaPalette::editUserFormulasRequested, this, [this] {
            if (m_cb.openFile)
                m_cb.openFile(FormulaLibrary::ensureUserFile(), false, false);
        });
        connect(m_formulas, &QDialog::finished, this, [this](int) { restoreEditorFocus(); });
    }
    if (m_host)
        m_formulas->move(m_host->mapToGlobal(QPoint((m_host->width() - m_formulas->width()) / 2, 56)));
    m_formulas->openPalette();
}

LanguageSelectorPopup *FocusCoordinator::ensureLangPopup()
{
    if (!m_langPopup) {
        m_langPopup = new LanguageSelectorPopup(m_host);
        connect(m_langPopup, &LanguageSelectorPopup::languageSelected, this, [this](const QString &id) {
            if (m_cb.setActiveTabLanguage)
                m_cb.setActiveTabLanguage(id);
            restoreEditorFocus();
        });
        connect(m_langPopup, &LanguageSelectorPopup::popupClosed, this, &FocusCoordinator::restoreEditorFocus);
        connect(m_langPopup, &LanguageSelectorPopup::newScratchRequested, this, [this](const QString &id) {
            if (m_cb.newUntitledTab)
                m_cb.newUntitledTab(id, false);
            restoreEditorFocus();
        });
        connect(m_langPopup, &LanguageSelectorPopup::insertTemplateRequested, this, [this](const QString &langId) {
            if (DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr; d && d->editor)
                if (const LanguageProfile *p = LanguageRegistry::instance().findById(langId);
                    p && !p->templateCode.isEmpty())
                    d->editor->setText(p->templateCode);
            restoreEditorFocus();
        });
        connect(m_langPopup, &LanguageSelectorPopup::latexEngineSelected, this, [this](const QString &eng) {
            if (!m_cb.latex)
                return;
            m_cb.latex->preview()->setEngineOverride(eng);
            if (DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr; d && d->editor && d->editor->isLatex())
                m_cb.latex->preview()->requestDraftNow();
        });
        connect(m_langPopup, &LanguageSelectorPopup::latexMainFileChooseRequested, this, [this] {
            if (m_cb.latex)
                m_cb.latex->chooseMainDocumentInteractive(m_cb.activeDoc ? m_cb.activeDoc() : nullptr);
        });
        connect(m_langPopup, &LanguageSelectorPopup::runTargetSelected, this, [this](const QString &target) {
            if (DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr; d && m_cb.runCoord) {
                d->runTarget = target;
                m_cb.runCoord->setSavedRunTargetFor(d->languageId, target);
                if (m_cb.statusMessage)
                    m_cb.statusMessage(tr("Bersaglio F5 impostato: %1").arg(target), 3000);
            }
        });
        connect(m_langPopup, &LanguageSelectorPopup::customRunCommandRequested, this, [this] {
            if (m_cb.runCoord)
                m_cb.runCoord->promptCustomRunCommandInteractive(m_cb.activeDoc ? m_cb.activeDoc() : nullptr);
        });
        connect(m_langPopup, &LanguageSelectorPopup::toolConfigured, this, [this](const QString &) {
            if (m_cb.updateTopBar)
                m_cb.updateTopBar();
        });
        connect(m_langPopup, &LanguageSelectorPopup::newJsonProfileRequested, this, [this] {
            if (!m_cb.runCoord)
                return;
            const QString filePath = m_cb.runCoord->createNewJsonProfileInteractive();
            if (!filePath.isEmpty() && m_cb.openFile)
                m_cb.openFile(filePath, false, false);
        });
    }
    return m_langPopup;
}

void FocusCoordinator::openLanguageSelector(QWidget *anchorWidget)
{
    DocumentRecord *cur = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
    if (cur && cur->kind != DocumentKind::Text)
        return;
    ensureLangPopup();

    LanguageSelectorContext ctx;
    ctx.currentLangId = cur ? cur->languageId : QStringLiteral("text");
    ctx.isEmptySheet = !cur || !cur->editor || cur->editor->text().trimmed().isEmpty();
    ctx.isLatex = cur && cur->editor && cur->editor->isLatex();
    ctx.latexMainFile = m_cb.latex ? m_cb.latex->currentMainRelPath() : QString();
    if (cur && !ctx.isLatex && m_cb.runCoord) {
        ctx.runTargets = m_cb.runCoord->runTargetsForLanguage(cur->languageId);
        ctx.selectedRunTarget =
            cur->runTarget.isEmpty() ? m_cb.runCoord->savedRunTargetFor(cur->languageId) : cur->runTarget;
        if (ctx.selectedRunTarget.isEmpty() && !ctx.runTargets.isEmpty())
            ctx.selectedRunTarget = ctx.runTargets.first();
    }
    const QPoint pos = anchorWidget ? anchorWidget->mapToGlobal(QPoint(0, anchorWidget->height() + 2))
                                    : (m_host ? m_host->mapToGlobal(QPoint(80, 48)) : QPoint(80, 48));
    m_langPopup->openAt(pos, ctx);
}

void FocusCoordinator::openToolConfigForActiveDoc()
{
    DocumentRecord *d = m_cb.activeDoc ? m_cb.activeDoc() : nullptr;
    if (!d)
        return;
    ensureLangPopup()->openToolConfigDialog(d->languageId, m_host);
    if (m_cb.updateTopBar)
        m_cb.updateTopBar();
    restoreEditorFocus();
}

void FocusCoordinator::applyTheme()
{
    if (m_findBar)
        m_findBar->applyTheme();
}
