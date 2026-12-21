#pragma once

#include "LanguageProfile.h"
#include "ThemeManager.h"

#include <QFutureWatcher>
#include <QHash>
#include <QPointer>
#include <QString>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <functional>
#include <memory>

class QLabel;
class QTextDocument;

struct MarkdownRenderResult {
    QString html;
    QString css;
    QStringList bodyChunks;              // popolato per documenti grandi (> 600 righe) per inserimento incrementale
    QHash<QString, QString> localImages; // key ("localimg:0") -> percorso canonico locale
    QVector<int> anchoredLines;          // righe sorgente (0-based) con ancora "l-<N>"
    int remoteImagesBlocked = 0;
};

// Parser GitHub-Flavored Markdown puro C++20 (thread-safe, zero rete, zero script):
// titoli, elenchi/annidati, elenchi attività, tabelle con allineamento, citazioni,
// codice colorato con i lexer di Lesto, link, immagini locali relative (remote -> segnaposto).
class MarkdownRenderer {
public:
    static MarkdownRenderResult render(const QString &markdown,
                                       const QString &baseDir,
                                       const ThemePalette &palette,
                                       const QVector<LanguageProfile> &profiles,
                                       const std::shared_ptr<std::atomic<bool>> &cancelFlag = {},
                                       const QString &allowedRootDir = {});
};

// QTextBrowser bloccato contro qualsiasi richiesta di rete: carica risorse solo da immagini locali pre-validate.
class SafeMarkdownBrowser : public QTextBrowser {
    Q_OBJECT
public:
    explicit SafeMarkdownBrowser(QWidget *parent = nullptr);

    void setAllowedLocalImages(const QHash<QString, QString> &map);
    void setStagingLocalImages(const QHash<QString, QString> &map);
    int blockedNetworkRequestsForTest() const { return m_blockedNetworkCount; }
    QVariant loadResource(int type, const QUrl &name) override;

private:
    QHash<QString, QString> m_localImages;
    QHash<QString, QString> m_stagingLocalImages;
    mutable int m_blockedNetworkCount = 0;
};

// Pannello laterale di anteprima Markdown in tempo reale (creato in modo pigro solo per schede Markdown).
class MarkdownPreviewPane : public QWidget {
    Q_OBJECT
public:
    explicit MarkdownPreviewPane(QWidget *parent = nullptr);
    ~MarkdownPreviewPane() override;

    void setSource(const QString &markdown,
                   const QString &baseDir,
                   quint64 revision,
                   bool immediate = false,
                   const QString &allowedRootDir = {});
    // Percorso pigro: evita di copiare editor->text() ad ogni tasto durante la digitazione continua su file grandi.
    void setDeferredSource(std::function<QString()> sourceProvider,
                           int approxLineCount,
                           const QString &baseDir,
                           quint64 revision,
                           bool immediate = false,
                           const QString &allowedRootDir = {});
    void cancelPending();
    void clear();
    void syncFromEditorScroll(int firstVisibleLine0, int totalLines);
    void applyTheme();

    // Accessori e hook per test e benchmark
    SafeMarkdownBrowser *browser() const { return m_browser; }
    QString renderedHtml() const { return m_lastHtml; }
    quint64 displayedRevision() const { return m_displayedRev; }
    int lastRemoteImagesBlocked() const { return m_lastRemoteBlocked; }
    void setExternalUrlHandlerForTest(std::function<void(const QUrl &)> handler)
    {
        m_externalUrlHandler = std::move(handler);
    }

signals:
    void previewUpdated(quint64 revision, double totalMs);
    void scrolledToFraction(double fraction);
    void localFileLinkClicked(const QString &absFilePath);
    void blockedLinkClicked(const QString &urlText);

protected:
    void hideEvent(QHideEvent *e) override;
    void showEvent(QShowEvent *e) override;

private:
    void scheduleRender(bool immediate);
    void launchAsyncRender();
    void onRenderReady(quint64 gen, quint64 revision, MarkdownRenderResult res, double startedAtMs);
    void pumpStagingChunks();
    void cancelStaging();
    bool hasPendingSource() const;
    void onAnchorClicked(const QUrl &url);

    struct RenderJobOutput {
        quint64 gen = 0;
        quint64 rev = 0;
        double startedAtMs = 0.0;
        MarkdownRenderResult result;
    };

    QWidget *m_header = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    SafeMarkdownBrowser *m_browser = nullptr;

    QString m_pendingMarkdown;
    std::function<QString()> m_sourceProvider;
    int m_approxLines = 0;
    QString m_baseDir;
    QString m_allowedRootDir;
    quint64 m_pendingRev = 0;
    quint64 m_displayedRev = 0;
    quint64 m_renderGen = 0;
    std::shared_ptr<std::atomic<bool>> m_cancelFlag;
    QFutureWatcher<RenderJobOutput> m_renderWatcher;
    QTimer m_debounceTimer;

    // Stato per costruzione incrementale del QTextDocument su file grandi (> 600 righe)
    QTextDocument *m_stagingDoc = nullptr;
    quint64 m_stagingGen = 0;
    quint64 m_stagingRev = 0;
    double m_stagingStartedAtMs = 0.0;
    MarkdownRenderResult m_stagingResult;
    int m_stagingChunkIdx = 0;

    QString m_lastHtml;
    QVector<int> m_anchoredLines;
    int m_lastRemoteBlocked = 0;
    bool m_syncingScroll = false;
    bool m_needsRenderOnShow = false;

    std::function<void(const QUrl &)> m_externalUrlHandler;
};
