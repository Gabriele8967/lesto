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
class QToolButton;

struct MarkdownChunk {
    int startLine0 = 0;           // prima riga sorgente (0-based) coperta dal blocco
    int endLine0 = 0;             // ultima riga sorgente (0-based, inclusa)
    quint64 contentHash = 0;      // hash FNV-1a 64-bit dell'HTML del chunk (diff O(1))
    bool hasComplexContainer = false; // true se contiene table/ul/ol/blockquote
    QString html;                 // HTML pulito senza <a name="..."> (evita O(N^2) in QTextFormatCollection)
};

struct MarkdownRenderResult {
    QString html;
    QString css;
    QVector<MarkdownChunk> chunks;
    QHash<QString, int> headingSlugs;    // slug titolo -> prima riga sorgente (0-based)
    QHash<QString, QString> localImages; // key ("localimg:0") -> percorso canonico locale
    int totalSourceLines = 0;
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
    void syncFromEditorScroll(int firstVisibleLine0, int totalLines, bool atBottom = false);
    void setTabMode(bool asTab);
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
    // Emesso appena la parte visibile dell'anteprima è aggiornata sullo schermo.
    void visiblePreviewUpdated(quint64 revision, double visibleMs);
    // Emesso quando l'intero documento (incluso layout completo) è aggiornato.
    void previewUpdated(quint64 revision, double totalMs);
    void scrolledToFraction(double fraction);
    void localFileLinkClicked(const QString &absFilePath);
    void blockedLinkClicked(const QString &urlText);
    void tabModeToggled(bool asTab);

protected:
    void hideEvent(QHideEvent *e) override;
    void showEvent(QShowEvent *e) override;

private:
    struct RenderJobOutput {
        quint64 gen = 0;
        quint64 rev = 0;
        double startedAtMs = 0.0;
        MarkdownRenderResult result;
    };

    struct RenderedChunk {
        int startLine0 = 0;
        int endLine0 = 0;
        quint64 contentHash = 0;
        bool hasComplexContainer = false;
        int firstBlock = 0;
        int blockCount = 0;
    };

    void scheduleRender(bool immediate);
    void launchAsyncRender();
    void onRenderReady(quint64 gen, quint64 revision, MarkdownRenderResult res, double startedAtMs);
    bool tryPatchInPlace(quint64 revision, MarkdownRenderResult &res, double startedAtMs);
    void pumpStagingChunks();
    void commitStagingDocument();
    void pumpBackgroundLayout();
    void cancelStaging();
    void stopBackgroundLayout();
    bool hasPendingSource() const;
    void scrollToSourceLine(int line0, int totalLines, bool atBottom);
    void onAnchorClicked(const QUrl &url);

    QWidget *m_header = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    QToolButton *m_tabBtn = nullptr;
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

    // Stato documento live per diff-patch in-place e sincronizzazione scorrimento O(log N)
    bool m_renderedDocOwned = false;
    QString m_renderedCss;
    QVector<RenderedChunk> m_renderedChunks;
    QHash<QString, int> m_headingSlugs;
    int m_totalSourceLines = 0;

    // Stato costruzione incrementale off-screen (fase 1: inserimento chunk <= 3,5 ms/fetta)
    QTextDocument *m_stagingDoc = nullptr;
    quint64 m_stagingGen = 0;
    quint64 m_stagingRev = 0;
    double m_stagingStartedAtMs = 0.0;
    MarkdownRenderResult m_stagingResult;
    QVector<RenderedChunk> m_stagingChunks;
    int m_stagingChunkIdx = 0;
    double m_stagingRestoreRatio = 0.0;
    bool m_stagingRestoreAtBottom = false;
    bool m_stagingRestoreScroll = false;

    // Fase 2: completamento layout dei blocchi sul documento live a fette <= 3,5 ms
    bool m_bgLayoutActive = false;
    quint64 m_bgLayoutGen = 0;
    quint64 m_bgLayoutRev = 0;
    double m_bgLayoutStartedAtMs = 0.0;
    int m_bgLayoutBlockIdx = 0;
    bool m_bgRestoreScroll = false;
    bool m_bgRestoreAtBottom = false;
    double m_bgRestoreRatio = 0.0;

    // Ultimo scorrimento dall'editor arrivato durante staging/render iniziale
    bool m_pendingScrollValid = false;
    int m_pendingScrollLine0 = 0;
    int m_pendingScrollTotalLines = 0;
    bool m_pendingScrollAtBottom = false;

    // Posizione salvata prima di un cambio tema / deduplicazione applyTheme()
    QString m_appliedThemeKey;
    bool m_savedRestoreValid = false;
    bool m_savedRestoreAtBottom = false;
    double m_savedRestoreRatio = 0.0;

    QString m_lastHtml;
    int m_lastRemoteBlocked = 0;
    bool m_syncingScroll = false;
    bool m_needsRenderOnShow = false;

    std::function<void(const QUrl &)> m_externalUrlHandler;
};
