#pragma once

#include "DocumentController.h"

#include <QMetaObject>
#include <QObject>
#include <QString>

#include <functional>

class LatexEditor;
class MarkdownPreviewPane;
class QSplitter;

// Coordinatore dedicato all'anteprima Markdown GFM in tempo reale:
// - istanziazione pigra del pannello (zero costo finché non si apre un file Markdown);
// - sincronizzazione bidirezionale dello scorrimento sorgente <-> anteprima;
// - cancellazione e svuotamento immediati al cambio scheda per evitare render fantasma o spreco di RAM.
class MarkdownCoordinator : public QObject {
    Q_OBJECT
public:
    MarkdownCoordinator(QSplitter *workSplit,
                        std::function<DocumentRecord *()> activeDocProvider,
                        std::function<QString()> fallbackBaseDirProvider,
                        QObject *parent = nullptr);

    static bool isMarkdown(const DocumentRecord *doc);
    bool activeTabIsMarkdown() const;

    MarkdownPreviewPane *pane() const { return m_pane; }
    MarkdownPreviewPane *ensurePane();
    bool isPaneVisible() const;

    void syncForDoc(const DocumentRecord *doc, bool immediate);
    void attachEditorScroll(LatexEditor *ed);
    void detachEditorScroll();
    void clearAndHide();
    void applyTheme();

signals:
    void openLocalFileRequested(const QString &absPath);
    void blockedLinkClicked(const QString &urlText);
    void tabModeToggled(bool asTab);

private:
    QSplitter *m_workSplit = nullptr;
    std::function<DocumentRecord *()> m_activeDoc;
    std::function<QString()> m_fallbackBaseDir;

    MarkdownPreviewPane *m_pane = nullptr;
    QMetaObject::Connection m_scrollConn;
    bool m_syncingFromPreview = false;
};
