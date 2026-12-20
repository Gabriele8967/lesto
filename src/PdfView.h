#pragma once

#include <QAbstractScrollArea>
#include <QHash>
#include <QImage>
#include <QSet>
#include <QSizeF>
#include <QThread>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <memory>
#include <optional>

class QPdfDocument;

// Lavoratore che apre i PDF e disegna le pagine fuori dal thread grafico.
class PdfRenderWorker : public QObject {
    Q_OBJECT
public:
    explicit PdfRenderWorker(std::shared_ptr<std::atomic<quint64>> generation);
    ~PdfRenderWorker() override;

public slots:
    void open(int docId, const QString &path);
    void render(int docId, int page, QSize pixelSize, quint64 generation);
    void close(int docId);

signals:
    void opened(int docId, const QVector<QSizeF> &pointSizes, const QString &error, double ms);
    void rendered(int docId, int page, const QImage &image, quint64 generation, double ms);

private:
    QHash<int, QPdfDocument *> m_docs;
    std::shared_ptr<std::atomic<quint64>> m_generation;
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
    void showRevision(const QString &pdfPath, quint64 rev, double editedAt, quint64 targetGen = 0);
    // #19: invalida il PDF corrente al cambio documento principale così un errore immediato su B
    // non mostra il PDF di A come "Ultima versione valida".
    void clearDocument();

    // Messaggio al centro quando non c'è ancora alcun PDF (per esempio il primo errore).
    void setPlaceholder(const QString &text);

    // Opzione pagina invertita (bianca di default anche in modalità scura).
    void setInvertPages(bool invert);
    bool invertPages() const { return m_invertPages; }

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
    bool fitWidth() const { return m_fitWidth; }
    void setZoomFactor(double z);
    void setFitWidth();
    void scrollToPage(int page, double fraction = 0);
    qint64 cachedImageBytes() const;

    // Restituisce true se tutte le pagine visibili della revisione corrente sono disegnate.
    bool visiblePagesReady() const;

signals:
    // La revisione è visibile sullo schermo (emesso dopo il disegno).
    void revisionShown(quint64 rev, double editedAt, double shownAt);
    void loadFailed(quint64 rev, const QString &error);
    // SyncTeX inverse: Ctrl+clic su una pagina (page 1-based, x/y in punti tipografici dall'angolo in alto a sinistra).
    void syncTexClicked(int page1Based, double xPt, double yPt);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void scrollContentsBy(int dx, int dy) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void mousePressEvent(QMouseEvent *) override;

private:
    struct Doc {
        int id = 0;
        quint64 targetGen = 0;
        quint64 rev = 0;
        double editedAt = 0;
        double requestedAt = 0;
        double openMs = 0;
        QVector<QSizeF> sizes; // punti tipografici
        QHash<int, QImage> images;
        QHash<int, QSize> inflight; // pagina → dimensione richiesta
    };

    void onOpened(int docId, const QVector<QSizeF> &sizes, const QString &error, double ms);
    void onRendered(int docId, int page, const QImage &image, quint64 generation, double ms);
    void updateLayout();
    void requestPages(Doc &doc, bool prefetch);
    QPair<int, int> visibleRange(const Doc &doc, int scrollY) const;
    QSize pixelSizeFor(const Doc &doc, int page) const;
    QRectF pageRect(const Doc &doc, int page) const; // coordinate del contenuto
    double contentHeight(const Doc &doc) const;
    double contentWidth(const Doc &doc) const;
    double scale() const { return m_scale; }
    void applyFitWidth(const Doc &doc);
    void maybeSwap();
    void evict();
    void bumpGeneration();
    QPair<int, double> anchor() const;
    int scrollYFor(const Doc &doc, int page, double fraction) const;

    QThread m_thread;
    PdfRenderWorker *m_worker = nullptr;
    std::shared_ptr<std::atomic<quint64>> m_generation;

    Doc m_cur;
    std::optional<Doc> m_next;
    int m_nextId = 1;
    double m_scale = 96.0 / 72.0; // pixel logici per punto
    bool m_fitWidth = true;
    bool m_invertPages = false;
    QString m_placeholder;
    std::optional<quint64> m_justSwapped;
    double m_swapEditedAt = 0;
    double m_renderMsForSwap = 0;

    // SyncTeX evidenziazione temporanea + precedenza scorrimento manuale
    int m_highlightPage = -1; // 0-based
    QRectF m_highlightPdfRect;
    QTimer m_highlightTimer;
    bool m_programmaticScroll = false;
    bool m_manualScrollRecently = false;
    QTimer m_manualScrollTimer;

    static constexpr int kGap = 12;
    static constexpr qint64 kMemoryBudget = 96ll * 1024 * 1024;
};
