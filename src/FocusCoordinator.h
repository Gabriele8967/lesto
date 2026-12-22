#pragma once

#include "DocumentController.h"

#include <QObject>
#include <QString>

#include <functional>

class FindReplaceBar;
class LanguageSelectorPopup;
class LatexCoordinator;
class LatexEditor;
class PdfDocumentTab;
class QuickOpenDialog;
class WorkspaceRunCoordinator;
class QVBoxLayout;
class QWidget;

class FormulaPalette;

// Coordinatore dedicato al ripristino affidabile del fuoco e cursore visibile (C1: g7.sh/g3.sh)
// e al ciclo di vita pigro delle barre/dialoghi/popup transitori (Trova/Sostituisci, Vai alla riga,
// Cerca file Ctrl+P, Selettore linguaggio Ctrl+L).
class FocusCoordinator : public QObject {
    Q_OBJECT
public:
    struct Callbacks {
        std::function<DocumentRecord *()> activeDoc;
        std::function<QString()> projectDir;
        std::function<bool()> isProjectTrusted;
        std::function<void(const QString &path, bool trusted, bool preview)> openFile;
        std::function<void(const QString &langId)> setActiveTabLanguage;
        std::function<void(const QString &langId, bool insertTemplate)> newUntitledTab;
        std::function<void()> updateTopBar;
        std::function<void(const QString &msg, int timeoutMs)> statusMessage;
        LatexCoordinator *latex = nullptr;
        WorkspaceRunCoordinator *runCoord = nullptr;
    };

    FocusCoordinator(QWidget *hostWindow,
                     QWidget *editorArea,
                     QVBoxLayout *editorAreaLayout,
                     Callbacks cb,
                     QObject *parent = nullptr);

    void restoreEditorFocus();

    FindReplaceBar *findReplaceBar() const { return m_findBar; }
    FindReplaceBar *ensureFindBar();
    void syncFindBarForDocument(DocumentRecord *doc);
    void openFindBar(bool replaceMode = false);
    void findNext();
    void findPrevious();
    void openGotoLineDialog();
    void openQuickOpen();
    void openFormulaPalette();
    void openLanguageSelector(QWidget *anchorWidget);
    void openToolConfigForActiveDoc();
    void applyTheme();

private:
    LatexEditor *activeEditor() const;
    PdfDocumentTab *activePdfTab() const;
    LanguageSelectorPopup *ensureLangPopup();

    QWidget *m_host = nullptr;
    QWidget *m_editorArea = nullptr;
    QVBoxLayout *m_editorAreaLayout = nullptr;
    Callbacks m_cb;

    FindReplaceBar *m_findBar = nullptr;
    QuickOpenDialog *m_quickOpen = nullptr;
    FormulaPalette *m_formulas = nullptr;
    LanguageSelectorPopup *m_langPopup = nullptr;
};
