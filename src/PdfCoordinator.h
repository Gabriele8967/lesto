#pragma once

#include "DocumentController.h"

#include <QObject>

#include <functional>

class LatexCoordinator;
class MarkdownCoordinator;
class PdfDocumentTab;
class PdfPreviewPane;
class ProjectContext;
class QAction;
class QLabel;
class QMenu;
class QPlainTextEdit;
class QSplitter;
class QToolButton;
class QWidget;

// Coordinatore dedicato a visualizzazione PDF (anteprima LaTeX + schede PDF autonome)
// e disposizione dei pannelli laterali di anteprima (Diviso / Solo sorgente / Solo anteprima, regola 440 px).
class PdfCoordinator : public QObject {
    Q_OBJECT
public:
    enum class ViewMode { Split, SourceOnly, PdfOnly };

    struct UiRefs {
        QWidget *hostWindow = nullptr;
        QSplitter *workSplit = nullptr;
        QWidget *editorArea = nullptr;
        PdfPreviewPane *pdfPane = nullptr;
        QWidget *diffPane = nullptr;
        QWidget *sidebar = nullptr;
        QToolButton *onSaveButton = nullptr;
        QToolButton *logButton = nullptr;
        QPlainTextEdit *logView = nullptr;
        QLabel *errorLabel = nullptr;
        QLabel *hintLabel = nullptr;
        MarkdownCoordinator *markdown = nullptr;
        LatexCoordinator *latex = nullptr;
        ProjectContext *project = nullptr;
    };

    struct Callbacks {
        std::function<DocumentRecord *()> activeDoc;
        std::function<bool()> sidebarVisible;
        std::function<void(bool)> setSidebarVisible;
        std::function<void()> scheduleSessionPersist;
    };

    PdfCoordinator(UiRefs ui, Callbacks cb, QObject *parent = nullptr);

    void wirePdfPane();
    QAction *attachInvertAction(QMenu *viewMenu);
    void wirePdfTab(PdfDocumentTab *pdfTab);

    static PdfDocumentTab *pdfTabOf(const DocumentRecord *doc);
    PdfDocumentTab *activePdfTab() const;

    void applyInvertPages(bool on, bool persist = true);
    bool invertPages() const { return m_invertPages; }

    void restoreLatexPaneView(bool fitWidth, double zoom);
    void restorePdfTabInitialView(PdfDocumentTab *pdfTab, int page, double zoom, bool fitWidth);

    ViewMode viewMode() const { return m_viewMode; }
    void setViewMode(ViewMode mode);
    void toggleSingleView();
    void updateVisibilityForCurrentTab();
    void enforceSmallScreenRule();
    void refreshLatexStatus();

private:
    UiRefs m_ui;
    Callbacks m_cb;
    QAction *m_invertAction = nullptr;
    bool m_invertPages = false;
    bool m_autoClosedSidebarForPreview = false;
    ViewMode m_viewMode = ViewMode::Split;
};
