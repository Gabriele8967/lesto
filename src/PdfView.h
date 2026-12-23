#pragma once

#include "SyncTex.h"

#include <QAbstractScrollArea>
#include <QHash>
#include <QImage>
#include <QList>
#include <QPolygonF>
#include <QSet>
#include <QSizeF>
#include <QThread>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <memory>
#include <functional>
#include <optional>

class QPdfDocument;

struct PdfSearchHit {
    int page = 0; // 0-based
    QVector<QRectF> rects; // coordinate PDF in punti
};

// Scurisce i contorni sfumati del testo nero su bianco (immagine RGB32): i caratteri sottili di LaTeX
// restano leggibili alle risoluzioni normali. Colori, sfondi e interno delle figure non cambiano.
void strengthenTextEdges(QImage &page);

// Pagina opaca (RGB32) su fondo bianco, sul posto: una seconda copia costerebbe 10-15 MB su uno schermo Retina.
QImage flattenOnWhite(QImage page);

// Lavoratore che apre i PDF, disegna le pagine, cerca testo ed estrae selezioni fuori dal thread grafico.
class PdfRenderWorker : public QObject {
    Q_OBJECT
public:
    explicit PdfRenderWorker(std::shared_ptr<std::atomic<quint64>> generation,
                             std::shared_ptr<std::atomic<bool>> abortAll);
    ~PdfRenderWorker() override;

public slots:
    void open(int docId, const QString &path, const QString &password = {});
    void render(int docId, int page, QSize pixelSize, quint64 generation);
    void search(int docId, quint64 searchGen, const QString &query, std::shared_ptr<std::atomic<bool>> cancelFlag);
    // La parola sotto pt e le sue vicine (vuota se il punto non è su del testo).
    void findWord(int docId, quint64 clickGen, int page, QPointF pt);
    void selectText(int docId, quint64 selGen, int page, QPointF startPt, QPointF endPt);
    void selectAllOnPage(int docId, quint64 selGen, int page);
    void close(int docId);
    void releaseMemory();

signals:
    void opened(int docId, const QVector<QSizeF> &pointSizes, const QString &error, bool passwordRequired, double ms);
    void rendered(int docId, int page, const QImage &image, quint64 generation, double ms);
    void searchCompleted(int docId, quint64 searchGen, const QVector<PdfSearchHit> &hits);
    void wordFound(int docId, quint64 clickGen, int page, QPointF pt, const PdfWordContext &word);
    void textSelected(int docId, quint64 selGen, int page, const QString &text, const QList<QPolygonF> &bounds);

private:
    QHash<int, QPdfDocument *> m_docs;
    std::shared_ptr<std::atomic<quint64>> m_generation;
    std::shared_ptr<std::atomic<bool>> m_abortAll;
};

// Visualizzatore PDF: mantiene la pagina vecchia finché la nuova è pronta,
// disegna prima le pagine visibili e poi al massimo una per lato, conserva
// posizione e zoom tra una revisione e l'altra, con un limite di memoria per le immagini.
// Supporta tema scuro sulla cornice, inversione opzionale della pagina PDF e SyncTeX.
class PdfView : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit PdfView(QWidget *parent = nullptr);
    ~PdfView() override;

    // Carica il PDF di una revisione. editedAt: istante dell'ultimo tasto (per le misure).
    void showRevision(const QString &pdfPath,
                      quint64 rev,
                      double editedAt,
                      quint64 targetGen = 0,
                      const QString &password = {});
    // Imposta posizione iniziale (da sessione) prima del primo swap del documento.
    void setInitialView(int page0, double zoom, bool fitWidth);
    // #19: invalida il PDF corrente al cambio documento principale così un errore immediato su B
    // non mostra il PDF di A come "Ultima versione valida".
    void clearDocument();

    // Messaggio al centro quando non c'è ancora alcun PDF (per esempio il primo errore).
    void setPlaceholder(const QString &text);

    // Opzione pagina invertita (bianca di default anche in modalità scura).
    void setInvertPages(bool invert);
    bool invertPages() const { return m_invertPages; }

    // Abilita selezione testo col mouse (per schede PDF standalone).
    void setTextSelectionEnabled(bool enabled) { m_textSelectionEnabled = enabled; }
    bool hasSelection() const { return !m_selectedText.isEmpty(); }
    QString selectedText() const { return m_selectedText; }
    void copySelection();
    // Libera le pagine disegnate che non servono: tutte se la vista è nascosta, quelle lontane se è ferma.
    void trimIdleImages();
    void selectAllOnPage(int page0 = -1);
    void clearSelection();

    // Ricerca testo asincrona nel PDF (Ctrl+F / F3 / Shift+F3).
    void searchText(const QString &query);
    void nextSearchMatch();
    void prevSearchMatch();
    void clearSearch();
    int searchMatchCount() const { return m_searchHits.size(); }
    int searchCurrentIndex() const { return m_searchIndex; }
    bool isSearching() const { return m_searching; }

    // Aggiorna i colori della cornice dal tema corrente.
    void applyTheme();

    // SyncTeX forward: scorre alla pagina e punto (coordinate PDF in pt, 1-based page) e evidenzia.
    // Rispetta la precedenza dello scorrimento manuale recente.
    void highlightPdfRect(int page1Based, const QRectF &pdfPointRect, bool forceScroll = true);
    void resetManualScrollFlag() { m_manualScrollRecently = false; }
    bool manualScrollActive() const { return m_manualScrollRecently; }

    quint64 displayedRevision() const { return m_cur.rev; }
    std::optional<quint64> pendingRevision() const;
    bool hasDocument() const { return m_cur.id != 0; }
    int pageCount() const { return int(m_cur.sizes.size()); }
    int currentPage() const;        // 0-based, pagina in alto nella vista
    double zoomFactor() const;      // 1.0 = 100%
    bool fitWidth() const { return m_fitMode == FitMode::FitWidth; }
    bool fitPage() const { return m_fitMode == FitMode::FitPage; }
    void setZoomFactor(double z);
    // Ingrandisce tenendo fermo il punto della pagina che sta in `pos` (coordinate della vista).
    void zoomAround(double z, const QPointF &pos);
    // Pulsanti e tasti: un passo in su o in giù attorno al centro della vista, 0 = larghezza del pannello.
    void zoomStep(int direction);
    void setFitWidth();
    void setFitPage();
    void scrollToPage(int page, double fraction = 0);
    qint64 cachedImageBytes() const;

    // Restituisce true se tutte le pagine visibili della revisione corrente sono disegnate.
    bool visiblePagesReady() const;

signals:
    // La revisione è visibile sullo schermo (emesso dopo il disegno).
    void revisionShown(quint64 rev, double editedAt, double shownAt);
    void loadFailed(quint64 rev, const QString &error);
    void passwordRequired(quint64 rev);
    void currentPageChanged(int page0, int totalPages);
    void zoomChanged(double zoomFactor);
    void searchResultsChanged(int currentIndex, int totalCount);
    void selectionChanged(bool hasSelection);
    // Dal PDF al sorgente: clic su una pagina, o Ctrl+clic dove il clic serve a selezionare il testo
    // (page 1-based, x/y in punti tipografici dall'angolo in alto a sinistra).
    void syncTexClicked(int page1Based, double xPt, double yPt, const PdfWordContext &word);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void hideEvent(QHideEvent *) override;
    void showEvent(QShowEvent *) override;
    void scrollContentsBy(int dx, int dy) override;
    bool viewportEvent(QEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;

private:
    enum class FitMode { Custom, FitWidth, FitPage };

    struct Doc {
        int id = 0;
        quint64 targetGen = 0;
        quint64 rev = 0;
        double editedAt = 0;
        double requestedAt = 0;
        double openMs = 0;
        QVector<QSizeF> sizes; // punti tipografici
        QHash<int, QImage> images;
        QHash<int, QImage> invertedImages; // cache pigra delle pagine invertite (evita ri-inversione ad ogni paint)
        QHash<int, QSize> inflight;        // pagina → dimensione richiesta
        qint64 cachedBytes = 0;            // contatore O(1) dei byte in images + invertedImages

        // Cache O(1)/O(log N) per layout su PDF con centinaia di pagine
        double layoutScale = -1.0;
        double maxPageWidthPt = 0.0;
        double totalHeight = 0.0;
        QVector<double> pageTops;
    };

    void onOpened(int docId, const QVector<QSizeF> &sizes, const QString &error, bool passwordNeeded, double ms);
    void onRendered(int docId, int page, const QImage &image, quint64 generation, double ms);
    void onSearchCompleted(int docId, quint64 searchGen, const QVector<PdfSearchHit> &hits);
    void onTextSelected(int docId, quint64 selGen, int page, const QString &text, const QList<QPolygonF> &bounds);
    void ensureLayoutCache(const Doc &doc) const;
    void updateLayout();
    void applyZoom(double z, const std::function<QPoint()> &scrollAfter);
    void requestPages(Doc &doc, bool prefetch);
    QPair<int, int> visibleRange(const Doc &doc, int scrollY) const;
    QSize pixelSizeFor(const Doc &doc, int page) const;
    QRectF pageRect(const Doc &doc, int page) const; // coordinate del contenuto
    double contentHeight(const Doc &doc) const;
    double contentWidth(const Doc &doc) const;
    double scale() const { return m_scale; }
    void applyFitWidth(const Doc &doc);
    void applyFitPage(const Doc &doc);
    void maybeSwap();
    void evict();
    void pruneOffscreenStaleImages();
    void scheduleTrim();
    void insertDocImage(Doc &doc, int page, const QImage &image);
    void removeDocImage(Doc &doc, int page);
    void clearDocInvertedImages(Doc &doc);
    void bumpGeneration();
    void scrollToSearchHit(int index);
    void requestSourceAt(const QPointF &viewportPos);
    void requestSelectionAt(int page, QPointF startPt, QPointF endPt);
    bool pointToPagePt(const QPointF &viewportPos, int &outPage, QPointF &outPt) const;
    void emitPageIfChanged();
    QPair<int, double> anchor() const;
    int scrollYFor(const Doc &doc, int page, double fraction) const;

    QThread *m_thread = nullptr;
    PdfRenderWorker *m_worker = nullptr;
    std::shared_ptr<std::atomic<quint64>> m_generation;
    std::shared_ptr<std::atomic<bool>> m_abortAll;

    Doc m_cur;
    std::optional<Doc> m_next;
    int m_nextId = 1;
    double m_scale = 96.0 / 72.0; // pixel logici per punto
    FitMode m_fitMode = FitMode::FitWidth;
    bool m_invertPages = false;
    QString m_placeholder;
    std::optional<quint64> m_justSwapped;
    double m_swapEditedAt = 0;
    double m_renderMsForSwap = 0;

    // Ripristino posizione iniziale (da sessione)
    bool m_hasInitialView = false;
    int m_initialPage = 0;
    double m_initialZoom = 1.0;
    bool m_initialFitWidth = true;
    int m_lastEmittedPage = -1;
    int m_lastEmittedTotal = -1;

    // Ricerca asincrona nel PDF
    quint64 m_searchGen = 0;
    std::shared_ptr<std::atomic<bool>> m_searchCancel;
    QString m_searchQuery;
    bool m_searching = false;
    QVector<PdfSearchHit> m_searchHits;
    int m_searchIndex = -1;

    // Selezione testo (Qt PDF 6.4)
    std::optional<QPointF> m_clickStart; // pressione che può diventare un clic verso il sorgente
    quint64 m_clickGen = 0;
    bool m_textSelectionEnabled = false;
    bool m_selecting = false;
    int m_selPage = -1;
    QPointF m_selStartPt;
    QPointF m_selEndPt;
    quint64 m_selGen = 0;
    QString m_selectedText;
    QList<QPolygonF> m_selectedBounds;
    QTimer m_selThrottle;

    // SyncTeX evidenziazione temporanea + precedenza scorrimento manuale
    int m_highlightPage = -1; // 0-based
    QRectF m_highlightPdfRect;
    QTimer m_highlightTimer;
    bool m_programmaticScroll = false;
    bool m_manualScrollRecently = false;
    QTimer m_manualScrollTimer;

    QTimer m_trimTimer; // libera le pagine che non servono quando l'anteprima è ferma o nascosta

    static constexpr int kGap = 12;
    static constexpr int kIdleTrimMs = 3000;
    static constexpr int kHiddenTrimMs = 10000;
    static constexpr qint64 kMemoryBudget = 48ll * 1024 * 1024;
};
