#pragma once

#include "DocumentController.h"

#include <QObject>
#include <QPointer>

#include <functional>

class EditorTabStrip;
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
        EditorTabStrip *tabStrip = nullptr;
        QWidget *editorArea = nullptr;
        PdfPreviewPane *pdfPane = nullptr;
        QWidget *diffPane = nullptr;
        QWidget *sidebar = nullptr;
        QToolButton *previewModeButton = nullptr;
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
    ~PdfCoordinator() override;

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
    // Mostra o nasconde l'anteprima accanto al testo (Ctrl+\, pulsante, ✕ o divisore trascinato fino al bordo).
    // La scelta e la larghezza sono dell'utente: vengono ricordate tra le sessioni.
    void togglePreview();
    void setPreviewShownByUser(bool shown);
    bool isPdfDetached() const { return m_pdfDetached; }
    void setPdfDetached(bool detached);
    bool isPdfAsTab() const { return m_pdfAsTab; }
    void setPdfAsTab(bool asTab);
    bool isMarkdownAsTab() const { return m_mdAsTab; }
    void setMarkdownAsTab(bool asTab);
    bool hasSidePreview() const;
    void updateVisibilityForCurrentTab();
    void enforceSmallScreenRule();
    void refreshLatexStatus();

signals:
    void viewChanged();

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    void removePreviewTab(QWidget *preview, QWidget *origin);
    QWidget *currentPreviewWidget() const;
    void applyPreviewShare(QWidget *preview);
    void onSplitterMoved(int handleIndex);

    double m_previewShare = 0.5; // parte della larghezza occupata dall'anteprima
    UiRefs m_ui;
    Callbacks m_cb;
    QAction *m_invertAction = nullptr;
    QWidget *m_detachedWindow = nullptr;
    bool m_pdfDetached = false;
    bool m_pdfAsTab = false;
    QPointer<QWidget> m_pdfTabOrigin; // documento da cui l'anteprima è diventata una scheda
    QPointer<QWidget> m_mdTabOrigin;
    bool m_mdAsTab = false;
    bool m_invertPages = false;
    bool m_autoClosedSidebarForPreview = false;
    ViewMode m_viewMode = ViewMode::Split;
};
