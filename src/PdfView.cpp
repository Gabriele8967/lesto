#include "PdfView.h"
#include "MemoryTrim.h"

#include "Clock.h"
#include "ThemeManager.h"
#include "TimingLog.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMenu>
#include <QMetaMethod>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QScrollBar>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>

Q_DECLARE_METATYPE(QVector<PdfSearchHit>)
Q_DECLARE_METATYPE(std::shared_ptr<std::atomic<bool>>)

// ---------------------------------------------------------------- lavoratore

PdfRenderWorker::PdfRenderWorker(std::shared_ptr<std::atomic<quint64>> generation,
                                 std::shared_ptr<std::atomic<bool>> abortAll)
    : m_generation(std::move(generation)), m_abortAll(std::move(abortAll))
{
}

PdfRenderWorker::~PdfRenderWorker()
{
    qDeleteAll(m_docs);
}

void PdfRenderWorker::open(int docId, const QString &path, const QString &password)
{
    if (m_abortAll && m_abortAll->load(std::memory_order_relaxed))
        return;
    const double t0 = Clock::nowMs();
    auto *doc = new QPdfDocument(this);
    if (!password.isEmpty())
        doc->setPassword(password);
    const QPdfDocument::Error err = doc->load(path);
    QVector<QSizeF> sizes;
    QString error;
    bool needPassword = false;
    if (err == QPdfDocument::Error::IncorrectPassword) {
        needPassword = true;
        error = password.isEmpty() ? QObject::tr("Questo PDF è protetto da password.")
                                   : QObject::tr("Password errata per questo PDF.");
        delete doc;
    } else if (err != QPdfDocument::Error::None || doc->pageCount() <= 0) {
        switch (err) {
        case QPdfDocument::Error::FileNotFound:
            error = QObject::tr("File PDF non trovato.");
            break;
        case QPdfDocument::Error::InvalidFileFormat:
            error = QObject::tr("File PDF corrotto o non valido.");
            break;
        case QPdfDocument::Error::UnsupportedSecurityScheme:
            error = QObject::tr("Schema di protezione PDF non supportato.");
            break;
        default:
            error = QObject::tr("Impossibile aprire il file PDF (file corrotto o vuoto).");
            break;
        }
        delete doc;
    } else {
        sizes.reserve(doc->pageCount());
        for (int i = 0; i < doc->pageCount(); ++i)
            sizes << doc->pagePointSize(i);
        m_docs.insert(docId, doc);
    }
    emit opened(docId, sizes, error, needPassword, Clock::nowMs() - t0);
}

void strengthenTextEdges(QImage &page)
{
    if (page.format() != QImage::Format_RGB32)
        return;
    constexpr int kWhite = 250;
    static const std::array<QRgb, 256> darker = [] {
        std::array<QRgb, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const int v = int(std::lround(255.0 * std::pow(i / 255.0, 1.8)));
            t[size_t(i)] = qRgb(v, v, v);
        }
        return t;
    }();
    const int w = page.width(), h = page.height();
    const auto white = [](QRgb c) { return qRed(c) >= kWhite && qGreen(c) >= kWhite && qBlue(c) >= kWhite; };
    // I pixel bianchi non vengono mai modificati: si può lavorare sul posto senza una copia.
    for (int y = 0; y < h; ++y) {
        auto *row = reinterpret_cast<QRgb *>(page.scanLine(y));
        const auto *up = y > 0 ? reinterpret_cast<const QRgb *>(page.constScanLine(y - 1)) : nullptr;
        const auto *down = y + 1 < h ? reinterpret_cast<const QRgb *>(page.constScanLine(y + 1)) : nullptr;
        for (int x = 0; x < w; ++x) {
            const QRgb c = row[x];
            const int g = qGreen(c);
            if (g >= kWhite || g == 0 || qRed(c) != g || qBlue(c) != g)
                continue;
            if ((x > 0 && white(row[x - 1])) || (x + 1 < w && white(row[x + 1])) || (up && white(up[x])) ||
                (down && white(down[x])))
                row[x] = darker[size_t(g)];
        }
    }
}

QImage flattenOnWhite(QImage page)
{
    if (page.format() != QImage::Format_ARGB32_Premultiplied)
        page = std::move(page).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = page.width(), h = page.height();
    for (int y = 0; y < h; ++y) {
        auto *row = reinterpret_cast<QRgb *>(page.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb c = row[x];
            // Colori già moltiplicati per l'opacità: sul bianco si aggiunge a ogni canale quanto manca.
            row[x] = c + (255u - (c >> 24)) * 0x01010101u;
        }
    }
    page.reinterpretAsFormat(QImage::Format_RGB32);
    return page;
}

void PdfRenderWorker::render(int docId, int page, QSize pixelSize, quint64 generation)
{
    if ((m_abortAll && m_abortAll->load(std::memory_order_relaxed)) ||
        generation < m_generation->load(std::memory_order_relaxed))
        return;
    QPdfDocument *doc = m_docs.value(docId);
    if (!doc)
        return;
    const double t0 = Clock::nowMs();
    QPdfDocumentRenderOptions opts;
    opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    QImage img = doc->render(page, pixelSize, opts);
    if (!img.isNull()) {
        // Pagina già opaca su bianco: il thread grafico la copia soltanto, senza fusione dei colori.
        img = flattenOnWhite(std::move(img));
        strengthenTextEdges(img);
    }
    emit rendered(docId, page, img, generation, Clock::nowMs() - t0);
}

void PdfRenderWorker::search(int docId,
                             quint64 searchGen,
                             const QString &query,
                             std::shared_ptr<std::atomic<bool>> cancelFlag)
{
    QVector<PdfSearchHit> hits;
    QPdfDocument *doc = m_docs.value(docId);
    if (!doc || query.isEmpty()) {
        emit searchCompleted(docId, searchGen, hits);
        return;
    }
    const int pages = doc->pageCount();
    const int qLen = query.size();
    constexpr int kMaxHits = 5000;
    for (int p = 0; p < pages; ++p) {
        if ((m_abortAll && m_abortAll->load(std::memory_order_relaxed)) ||
            (cancelFlag && cancelFlag->load(std::memory_order_relaxed)))
            return;
        const QString pageText = doc->getAllText(p).text();
        if (pageText.isEmpty())
            continue;
        int pos = 0;
        while (pos < pageText.size()) {
            const int idx = pageText.indexOf(query, pos, Qt::CaseInsensitive);
            if (idx < 0)
                break;
            if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
                return;
            const QPdfSelection sel = doc->getSelectionAtIndex(p, idx, qLen);
            PdfSearchHit hit;
            hit.page = p;
            for (const QPolygonF &poly : sel.bounds())
                hit.rects.push_back(poly.boundingRect());
            if (hit.rects.isEmpty() && sel.isValid() && !sel.boundingRectangle().isNull())
                hit.rects.push_back(sel.boundingRectangle());
            hits.push_back(std::move(hit));
            if (hits.size() >= kMaxHits)
                break;
            pos = idx + qLen;
        }
        if (hits.size() >= kMaxHits)
            break;
    }
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
        return;
    emit searchCompleted(docId, searchGen, hits);
}

void PdfRenderWorker::findWord(int docId, quint64 clickGen, int page, QPointF pt)
{
    PdfWordContext found;
    QPdfDocument *doc = m_docs.value(docId);
    if (doc && page >= 0 && page < doc->pageCount()) {
        constexpr double kTolerance = 3.0; // punti: basta cliccare vicino alla parola
        constexpr int kNeighbours = 4;
        const QString text = doc->getAllText(page).text();
        const auto words = SyncTexRunner::pdfWords(text);
        const auto distance = [&](int from, int to) { // dal punto alle parole [from, to)
            const int start = words[from].first;
            const int length = words[to - 1].first + words[to - 1].second - start;
            double nearest = 1e9;
            for (const QPolygonF &poly : doc->getSelectionAtIndex(page, start, length).bounds()) {
                const QRectF r = poly.boundingRect();
                const double dx = qMax(0.0, qMax(r.left() - pt.x(), pt.x() - r.right()));
                const double dy = qMax(0.0, qMax(r.top() - pt.y(), pt.y() - r.bottom()));
                nearest = qMin(nearest, dx + dy);
            }
            return nearest;
        };
        // Qt ricarica la pagina a ogni richiesta (alcuni ms): si dimezza l'intervallo, non si provano tutte.
        int lo = 0;
        int hi = int(words.size());
        int best = -1;
        if (hi > 0 && distance(lo, hi) <= kTolerance) {
            while (hi - lo > 1) {
                if (m_abortAll && m_abortAll->load(std::memory_order_relaxed))
                    return;
                const int mid = (lo + hi) / 2;
                const double left = distance(lo, mid);
                if (left <= 0 || left < distance(mid, hi))
                    hi = mid;
                else
                    lo = mid;
            }
            best = lo;
        }
        const auto word = [&](int i) { return SyncTexRunner::plainWord(text.mid(words[i].first, words[i].second)); };
        if (best >= 0) {
            found.word = word(best);
            for (int i = best - 1; i >= qMax(0, best - kNeighbours); --i)
                found.before << word(i);
            for (int i = best + 1; i < qMin(int(words.size()), best + 1 + kNeighbours); ++i)
                found.after << word(i);
        }
    }
    emit wordFound(docId, clickGen, page, pt, found);
}

void PdfRenderWorker::selectText(int docId, quint64 selGen, int page, QPointF startPt, QPointF endPt)
{
    QPdfDocument *doc = m_docs.value(docId);
    if (!doc || page < 0 || page >= doc->pageCount()) {
        emit textSelected(docId, selGen, page, {}, {});
        return;
    }
    QPdfSelection sel = doc->getSelection(page, startPt, endPt);
    if (!sel.isValid() || sel.text().isEmpty()) {
        // Qt PDF 6.4 (PDFium) richiede che startPt/endPt tocchino direttamente un glifo:
        // se il drag parte/termina nel margine bianco, individua le parole che intersecano il rettangolo.
        const QRectF box = QRectF(startPt, endPt).normalized();
        if (box.width() > 4.0 || box.height() > 4.0) {
            const QString all = doc->getAllText(page).text();
            int minIdx = -1, maxEnd = -1;
            int i = 0;
            const int n = all.size();
            while (i < n) {
                if (m_abortAll && m_abortAll->load(std::memory_order_relaxed))
                    return;
                while (i < n && all.at(i).isSpace())
                    ++i;
                if (i >= n)
                    break;
                int j = i;
                while (j < n && !all.at(j).isSpace())
                    ++j;
                const QPdfSelection ws = doc->getSelectionAtIndex(page, i, j - i);
                if (ws.isValid() && ws.boundingRectangle().intersects(box)) {
                    if (minIdx < 0)
                        minIdx = i;
                    maxEnd = j;
                }
                i = j;
            }
            if (minIdx >= 0 && maxEnd > minIdx)
                sel = doc->getSelectionAtIndex(page, minIdx, maxEnd - minIdx);
        }
    }
    if (!sel.isValid() || sel.text().isEmpty()) {
        emit textSelected(docId, selGen, page, {}, {});
        return;
    }
    emit textSelected(docId, selGen, page, sel.text(), sel.bounds());
}

void PdfRenderWorker::selectAllOnPage(int docId, quint64 selGen, int page)
{
    QPdfDocument *doc = m_docs.value(docId);
    if (!doc || page < 0 || page >= doc->pageCount()) {
        emit textSelected(docId, selGen, page, {}, {});
        return;
    }
    const QPdfSelection all = doc->getAllText(page);
    if (!all.isValid() || all.text().isEmpty()) {
        emit textSelected(docId, selGen, page, {}, {});
        return;
    }
    const QPdfSelection sel = doc->getSelectionAtIndex(page, 0, all.text().size());
    if (sel.isValid() && !sel.text().isEmpty())
        emit textSelected(docId, selGen, page, sel.text(), sel.bounds());
    else
        emit textSelected(docId, selGen, page, all.text(), all.bounds());
}

void PdfRenderWorker::close(int docId)
{
    delete m_docs.take(docId);
}

void PdfRenderWorker::releaseMemory()
{
    MemoryTrim::releaseUnused();
}

// ---------------------------------------------------------------- vista

PdfView::PdfView(QWidget *parent)
    : QAbstractScrollArea(parent),
      m_generation(std::make_shared<std::atomic<quint64>>(1)),
      m_abortAll(std::make_shared<std::atomic<bool>>(false))
{
    // Con "adatta larghezza" una barra che appare e scompare cambia la larghezza utile, quindi lo zoom,
    // quindi l'altezza della pagina, quindi di nuovo la barra: un ciclo infinito. Spazio sempre riservato.
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    qRegisterMetaType<QVector<PdfSearchHit>>();
    qRegisterMetaType<QList<QPolygonF>>();
    qRegisterMetaType<PdfWordContext>();
    qRegisterMetaType<std::shared_ptr<std::atomic<bool>>>();

    setFocusPolicy(Qt::StrongFocus);
    viewport()->setAutoFillBackground(false);
    viewport()->setMouseTracking(true);
    verticalScrollBar()->setSingleStep(40);
    horizontalScrollBar()->setSingleStep(40);

    m_highlightTimer.setSingleShot(true);
    connect(&m_highlightTimer, &QTimer::timeout, this, [this] {
        m_highlightPage = -1;
        viewport()->update();
    });

    m_manualScrollTimer.setSingleShot(true);
    connect(&m_manualScrollTimer, &QTimer::timeout, this, [this] { m_manualScrollRecently = false; });

    m_trimTimer.setSingleShot(true);
    connect(&m_trimTimer, &QTimer::timeout, this, &PdfView::trimIdleImages);

    m_selThrottle.setSingleShot(true);
    m_selThrottle.setInterval(25);
    connect(&m_selThrottle, &QTimer::timeout, this, [this] {
        if (m_selecting && m_selPage >= 0 && m_selPage < m_cur.sizes.size())
            requestSelectionAt(m_selPage, m_selStartPt, m_selEndPt);
    });

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &PdfView::applyTheme);

    m_thread = new QThread;
    m_worker = new PdfRenderWorker(m_generation, m_abortAll);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
    connect(m_worker, &PdfRenderWorker::opened, this, &PdfView::onOpened);
    connect(m_worker, &PdfRenderWorker::rendered, this, &PdfView::onRendered);
    connect(m_worker, &PdfRenderWorker::searchCompleted, this, &PdfView::onSearchCompleted);
    connect(m_worker, &PdfRenderWorker::textSelected, this, &PdfView::onTextSelected);
    connect(m_worker, &PdfRenderWorker::wordFound, this,
            [this](int, quint64 clickGen, int page, QPointF pt, const PdfWordContext &word) {
                if (clickGen == m_clickGen)
                    emit syncTexClicked(page + 1, pt.x(), pt.y(), word);
            });
    m_thread->setObjectName("pdf-render");
    m_thread->start();
}

PdfView::~PdfView()
{
    if (m_abortAll)
        m_abortAll->store(true, std::memory_order_relaxed);
    if (m_searchCancel)
        m_searchCancel->store(true, std::memory_order_relaxed);
    if (m_worker)
        m_worker->disconnect(this);
    if (m_thread) {
        m_thread->quit();
        // Attesa breve e limitata: se il worker è in una chiamata PDFium lenta, si pulisce da solo
        // su finished -> deleteLater() senza mai bloccare la chiusura della scheda nella GUI!
        m_thread->wait(20);
        m_thread = nullptr;
    }
    m_worker = nullptr;
}

void PdfView::applyTheme()
{
    viewport()->update();
}

void PdfView::setInvertPages(bool invert)
{
    if (m_invertPages == invert)
        return;
    m_invertPages = invert;
    if (!invert) {
        clearDocInvertedImages(m_cur);
        if (m_next)
            clearDocInvertedImages(*m_next);
    }
    viewport()->update();
}

std::optional<quint64> PdfView::pendingRevision() const
{
    if (!m_next)
        return std::nullopt;
    return m_next->rev;
}

void PdfView::setPlaceholder(const QString &text)
{
    m_placeholder = text;
    viewport()->update();
}

void PdfView::setInitialView(int page0, double zoom, bool fitWidth)
{
    m_hasInitialView = true;
    m_initialPage = qMax(0, page0);
    m_initialZoom = qBound(0.25, zoom, 6.0);
    m_initialFitWidth = fitWidth;
}

void PdfView::clearDocument()
{
    if (m_searchCancel)
        m_searchCancel->store(true, std::memory_order_relaxed);
    m_searchHits.clear();
    m_searchIndex = -1;
    m_searching = false;
    clearSelection();

    if (m_cur.id)
        QMetaObject::invokeMethod(m_worker, "close", Qt::QueuedConnection, Q_ARG(int, m_cur.id));
    if (m_next) {
        QMetaObject::invokeMethod(m_worker, "close", Qt::QueuedConnection, Q_ARG(int, m_next->id));
        m_next.reset();
    }
    m_cur = Doc{};
    m_generation->fetch_add(1, std::memory_order_relaxed);
    m_placeholder.clear();
    m_highlightPdfRect = QRectF();
    m_highlightPage = -1;
    m_lastEmittedPage = -1;
    m_lastEmittedTotal = -1;
    updateLayout();
    viewport()->update();
}

void PdfView::showRevision(const QString &pdfPath,
                           quint64 rev,
                           double editedAt,
                           quint64 targetGen,
                           const QString &password)
{
    // #19: targetGen == 0 (default) significa "stesso target corrente"; un targetGen più nuovo
    // azzera il confronto di revisione (al cambio documento accetta rev più basse), mentre un
    // targetGen esplicitamente più vecchio viene scartato.
    const quint64 effTarget = (targetGen == 0) ? m_cur.targetGen : targetGen;
    if (targetGen != 0 && m_cur.id && targetGen < m_cur.targetGen)
        return;
    if (m_cur.id && effTarget == m_cur.targetGen && rev < m_cur.rev)
        return;
    if (m_next && effTarget == m_next->targetGen && rev < m_next->rev)
        return;
    if (m_next)
        QMetaObject::invokeMethod(m_worker, "close", Qt::QueuedConnection, Q_ARG(int, m_next->id));
    Doc d;
    d.id = ++m_nextId;
    d.targetGen = effTarget;
    d.rev = rev;
    d.editedAt = editedAt;
    d.requestedAt = Clock::nowMs();
    m_next = d;
    QMetaObject::invokeMethod(m_worker, "open", Qt::QueuedConnection, Q_ARG(int, d.id), Q_ARG(QString, pdfPath),
                              Q_ARG(QString, password));
}

void PdfView::onOpened(int docId, const QVector<QSizeF> &sizes, const QString &error, bool passwordNeeded, double ms)
{
    if (!m_next || m_next->id != docId) {
        QMetaObject::invokeMethod(m_worker, "close", Qt::QueuedConnection, Q_ARG(int, docId));
        return;
    }
    if (!error.isEmpty()) {
        const quint64 rev = m_next->rev;
        m_next.reset();
        if (passwordNeeded)
            emit passwordRequired(rev);
        emit loadFailed(rev, error);
        return;
    }
    m_next->sizes = sizes;
    m_next->openMs = ms;
    if (!m_cur.id && m_hasInitialView) {
        if (m_initialFitWidth) {
            m_fitMode = FitMode::FitWidth;
            applyFitWidth(*m_next);
        } else {
            m_fitMode = FitMode::Custom;
            m_scale = m_initialZoom * 96.0 / 72.0;
        }
    } else if (!m_cur.id || m_fitMode == FitMode::FitWidth) {
        applyFitWidth(*m_next);
    } else if (m_fitMode == FitMode::FitPage) {
        applyFitPage(*m_next);
    }
    requestPages(*m_next, false);
    maybeSwap();
}

void PdfView::insertDocImage(Doc &doc, int page, const QImage &image)
{
    auto it = doc.images.find(page);
    if (it != doc.images.end())
        doc.cachedBytes -= it.value().sizeInBytes();
    auto invIt = doc.invertedImages.find(page);
    if (invIt != doc.invertedImages.end()) {
        doc.cachedBytes -= invIt.value().sizeInBytes();
        doc.invertedImages.erase(invIt);
    }
    doc.images.insert(page, image);
    doc.cachedBytes += image.sizeInBytes();
}

void PdfView::removeDocImage(Doc &doc, int page)
{
    auto it = doc.images.find(page);
    if (it != doc.images.end()) {
        doc.cachedBytes -= it.value().sizeInBytes();
        doc.images.erase(it);
    }
    auto invIt = doc.invertedImages.find(page);
    if (invIt != doc.invertedImages.end()) {
        doc.cachedBytes -= invIt.value().sizeInBytes();
        doc.invertedImages.erase(invIt);
    }
}

void PdfView::clearDocInvertedImages(Doc &doc)
{
    for (auto it = doc.invertedImages.constBegin(); it != doc.invertedImages.constEnd(); ++it)
        doc.cachedBytes -= it.value().sizeInBytes();
    doc.invertedImages.clear();
}

void PdfView::onRendered(int docId, int page, const QImage &image, quint64 generation, double ms)
{
    Doc *d = nullptr;
    if (m_cur.id == docId)
        d = &m_cur;
    else if (m_next && m_next->id == docId)
        d = &*m_next;
    if (!d || image.isNull())
        return;
    if (generation < m_generation->load(std::memory_order_relaxed))
        return;
    d->inflight.remove(page);
    insertDocImage(*d, page, image);
    scheduleTrim();
    if (d == &m_cur) {
        evict();
        viewport()->update();
    } else {
        m_renderMsForSwap += ms;
        maybeSwap();
    }
}

void PdfView::ensureLayoutCache(const Doc &doc) const
{
    if (doc.layoutScale == m_scale && doc.pageTops.size() == doc.sizes.size())
        return;
    Doc &mut = const_cast<Doc &>(doc);
    mut.layoutScale = m_scale;
    mut.pageTops.resize(doc.sizes.size());
    double y = kGap;
    double maxW = 0.0;
    for (int i = 0; i < doc.sizes.size(); ++i) {
        mut.pageTops[i] = y;
        const QSizeF &s = doc.sizes.at(i);
        maxW = qMax(maxW, s.width());
        y += s.height() * m_scale + kGap;
    }
    mut.maxPageWidthPt = maxW;
    mut.totalHeight = y;
}

QPair<int, double> PdfView::anchor() const
{
    if (!m_cur.id || m_cur.sizes.isEmpty())
        return {0, 0};
    ensureLayoutCache(m_cur);
    const int y = verticalScrollBar()->value();
    auto it = std::upper_bound(m_cur.pageTops.begin(), m_cur.pageTops.end(), double(y));
    int i = int(it - m_cur.pageTops.begin()) - 1;
    if (i < 0)
        i = 0;
    const double top = m_cur.pageTops[i];
    const double h = m_cur.sizes.at(i).height() * m_scale;
    if (top + h + kGap <= y && i + 1 < m_cur.sizes.size())
        ++i;
    const double t2 = m_cur.pageTops[i];
    const double h2 = m_cur.sizes.at(i).height() * m_scale;
    const double frac = h2 > 0 ? qBound(0.0, (y - t2) / h2, 1.0) : 0.0;
    return {i, frac};
}

int PdfView::scrollYFor(const Doc &doc, int page, double fraction) const
{
    if (doc.sizes.isEmpty())
        return 0;
    ensureLayoutCache(doc);
    page = qBound(0, page, int(doc.sizes.size()) - 1);
    if (page == 0 && fraction <= 0.0)
        return 0;
    const double top = doc.pageTops[page];
    const double h = doc.sizes.at(page).height() * m_scale;
    return qMax(0, int(std::ceil(top + fraction * h)));
}

void PdfView::maybeSwap()
{
    if (!m_next || m_next->sizes.isEmpty())
        return;
    int targetPage = 0;
    double targetFrac = 0.0;
    if (!m_cur.id && m_hasInitialView) {
        targetPage = qBound(0, m_initialPage, int(m_next->sizes.size()) - 1);
        targetFrac = 0.0;
    } else {
        auto [p, f] = anchor();
        targetPage = p;
        targetFrac = f;
    }
    const int y = scrollYFor(*m_next, targetPage, targetFrac);
    auto [first, last] = visibleRange(*m_next, y);
    for (int p = first; p <= last; ++p) {
        auto it = m_next->images.constFind(p);
        if (it == m_next->images.constEnd() || it->size() != pixelSizeFor(*m_next, p))
            return;
    }
    // Prima dello swap azzera selezione, drag e generazione così Copia non restituisce MAI testo
    // della revisione precedente e un drag non può indicizzare pagine inesistenti!
    m_selThrottle.stop();
    ++m_selGen;
    m_selecting = false;
    m_selPage = -1;
    clearSelection();

    const int oldId = m_cur.id;
    m_cur = std::move(*m_next);
    m_next.reset();
    m_hasInitialView = false;
    if (oldId)
        QMetaObject::invokeMethod(m_worker, "close", Qt::QueuedConnection, Q_ARG(int, oldId));
    m_placeholder.clear();
    updateLayout();
    m_programmaticScroll = true;
    verticalScrollBar()->setValue(y);
    m_programmaticScroll = false;
    m_justSwapped = m_cur.rev;
    m_swapEditedAt = m_cur.editedAt;
    emitPageIfChanged();
    emit zoomChanged(zoomFactor());
    if (!m_searchQuery.isEmpty())
        searchText(m_searchQuery);
    requestPages(m_cur, true);
    if (m_next)
        requestPages(*m_next, false);
    viewport()->update();
}

QRectF PdfView::pageRect(const Doc &doc, int page) const
{
    if (page < 0 || page >= doc.sizes.size())
        return {};
    ensureLayoutCache(doc);
    const QSizeF s = doc.sizes.at(page) * m_scale;
    const double cw = contentWidth(doc);
    const double x = (cw - s.width()) / 2.0;
    return QRectF(x, doc.pageTops[page], s.width(), s.height());
}

double PdfView::contentHeight(const Doc &doc) const
{
    if (doc.sizes.isEmpty())
        return kGap;
    ensureLayoutCache(doc);
    return doc.totalHeight;
}

double PdfView::contentWidth(const Doc &doc) const
{
    if (doc.sizes.isEmpty())
        return viewport()->width();
    ensureLayoutCache(doc);
    return qMax<double>(doc.maxPageWidthPt * m_scale + 2 * kGap, viewport()->width());
}

QPair<int, int> PdfView::visibleRange(const Doc &doc, int scrollY) const
{
    if (doc.sizes.isEmpty())
        return {0, -1};
    ensureLayoutCache(doc);
    const int h = viewport()->height();
    const double bottom = double(scrollY + h);
    auto it = std::upper_bound(doc.pageTops.begin(), doc.pageTops.end(), double(scrollY));
    int start = qMax(0, int(it - doc.pageTops.begin()) - 1);
    int first = -1, last = -1;
    for (int i = start; i < doc.sizes.size(); ++i) {
        const double top = doc.pageTops[i];
        if (top > bottom)
            break;
        const double ph = doc.sizes.at(i).height() * m_scale;
        if (top + ph >= scrollY) {
            if (first < 0)
                first = i;
            last = i;
        }
    }
    if (first < 0)
        return {int(doc.sizes.size()) - 1, int(doc.sizes.size()) - 1};
    return {first, last};
}

QSize PdfView::pixelSizeFor(const Doc &doc, int page) const
{
    const qreal dpr = devicePixelRatioF();
    const QSizeF s = doc.sizes.at(page) * m_scale * dpr;
    return QSize(qMax(1, int(std::lround(s.width()))), qMax(1, int(std::lround(s.height()))));
}

void PdfView::requestPages(Doc &doc, bool prefetch)
{
    if (doc.sizes.isEmpty())
        return;
    int y = 0;
    if (&doc == &m_cur) {
        y = verticalScrollBar()->value();
    } else if (!m_cur.id && m_hasInitialView) {
        y = scrollYFor(doc, m_initialPage, 0.0);
    } else {
        auto [p, f] = anchor();
        y = scrollYFor(doc, p, f);
    }
    auto [vf, vl] = visibleRange(doc, y);
    int first = vf, last = vl;
    if (prefetch) {
        first = qMax(0, first - 1);
        last = qMin(int(doc.sizes.size()) - 1, last + 1);
    }
    const quint64 gen = m_generation->load(std::memory_order_relaxed);
    QVector<int> order;
    order.reserve(last - first + 1);
    for (int p = vf; p <= vl; ++p)
        order << p;
    for (int p = first; p <= last; ++p)
        if (p < vf || p > vl)
            order << p;
    for (int p : order) {
        const QSize need = pixelSizeFor(doc, p);
        auto it = doc.images.constFind(p);
        if (it != doc.images.constEnd() && it->size() == need)
            continue;
        if (doc.inflight.value(p) == need)
            continue;
        doc.inflight.insert(p, need);
        QMetaObject::invokeMethod(m_worker, "render", Qt::QueuedConnection, Q_ARG(int, doc.id), Q_ARG(int, p),
                                  Q_ARG(QSize, need), Q_ARG(quint64, gen));
    }
}

void PdfView::evict()
{
    if (cachedImageBytes() <= kMemoryBudget)
        return;
    auto [first, last] = visibleRange(m_cur, verticalScrollBar()->value());
    QList<int> pages = m_cur.images.keys();
    std::sort(pages.begin(), pages.end(), [&](int a, int b) {
        auto dist = [&](int p) { return p < first ? first - p : p > last ? p - last : 0; };
        return dist(a) > dist(b);
    });
    for (int p : pages) {
        if (cachedImageBytes() <= kMemoryBudget || (p >= first && p <= last))
            break;
        removeDocImage(m_cur, p);
    }
}

void PdfView::scheduleTrim()
{
    m_trimTimer.start(isVisible() ? kIdleTrimMs : kHiddenTrimMs);
}

void PdfView::trimIdleImages()
{
    // Anteprima nascosta o scheda in secondo piano: nessuna pagina serve, si ridisegnano in pochi millisecondi.
    // Anteprima ferma: bastano le pagine visibili e le vicine, già pronte per lo scorrimento.
    int first = 0, last = -1;
    if (isVisible()) {
        std::tie(first, last) = visibleRange(m_cur, verticalScrollBar()->value());
        --first;
        ++last;
    }
    const QList<int> pages = m_cur.images.keys();
    for (int p : pages) {
        if (p < first || p > last)
            removeDocImage(m_cur, p);
    }
    QMetaObject::invokeMethod(m_worker, "releaseMemory", Qt::QueuedConnection);
}

void PdfView::hideEvent(QHideEvent *e)
{
    QAbstractScrollArea::hideEvent(e);
    scheduleTrim();
}

void PdfView::showEvent(QShowEvent *e)
{
    QAbstractScrollArea::showEvent(e);
    requestPages(m_cur, true);
    scheduleTrim();
}

void PdfView::pruneOffscreenStaleImages()
{
    if (!m_cur.id || m_cur.images.isEmpty())
        return;
    auto [first, last] = visibleRange(m_cur, verticalScrollBar()->value());
    QVector<int> toDrop;
    for (auto it = m_cur.images.constBegin(); it != m_cur.images.constEnd(); ++it) {
        const int p = it.key();
        if (p < first || p > last) {
            if (p >= m_cur.sizes.size() || it.value().size() != pixelSizeFor(m_cur, p))
                toDrop.push_back(p);
        }
    }
    for (int p : toDrop)
        removeDocImage(m_cur, p);
}

qint64 PdfView::cachedImageBytes() const
{
    return m_cur.cachedBytes + (m_next ? m_next->cachedBytes : 0);
}

bool PdfView::visiblePagesReady() const
{
    if (!m_cur.id)
        return false;
    auto [first, last] = visibleRange(m_cur, verticalScrollBar()->value());
    for (int p = first; p <= last; ++p) {
        auto it = m_cur.images.constFind(p);
        if (it == m_cur.images.constEnd() || it->size() != pixelSizeFor(m_cur, p))
            return false;
    }
    return true;
}

void PdfView::updateLayout()
{
    const Doc &d = m_cur;
    const int vh = viewport()->height(), vw = viewport()->width();
    verticalScrollBar()->setPageStep(vh);
    horizontalScrollBar()->setPageStep(vw);
    verticalScrollBar()->setRange(0, qMax(0, int(contentHeight(d)) - vh));
    horizontalScrollBar()->setRange(0, qMax(0, int(contentWidth(d)) - vw));
}

void PdfView::applyFitWidth(const Doc &doc)
{
    if (doc.sizes.isEmpty())
        return;
    double maxW = 0;
    for (const QSizeF &s : doc.sizes)
        maxW = qMax(maxW, s.width());
    if (maxW <= 0)
        return;
    const double avail = qMax(50, viewport()->width() - 2 * kGap);
    const double s = avail / maxW;
    if (std::abs(s - m_scale) > 1e-3) {
        m_scale = s;
        bumpGeneration();
    }
}

void PdfView::applyFitPage(const Doc &doc)
{
    if (doc.sizes.isEmpty())
        return;
    const int p = qBound(0, currentPage(), int(doc.sizes.size()) - 1);
    const QSizeF ps = doc.sizes.at(p);
    if (ps.width() <= 0 || ps.height() <= 0)
        return;
    const double availW = qMax(50, viewport()->width() - 2 * kGap);
    const double availH = qMax(50, viewport()->height() - 2 * kGap);
    const double s = qMin(availW / ps.width(), availH / ps.height());
    if (std::abs(s - m_scale) > 1e-3) {
        m_scale = s;
        bumpGeneration();
    }
}

void PdfView::bumpGeneration()
{
    m_generation->fetch_add(1, std::memory_order_relaxed);
    m_cur.inflight.clear();
    if (m_next)
        m_next->inflight.clear();
}

void PdfView::emitPageIfChanged()
{
    const int total = int(m_cur.sizes.size());
    const int cur = total > 0 ? anchor().first : 0;
    if (cur != m_lastEmittedPage || total != m_lastEmittedTotal) {
        m_lastEmittedPage = cur;
        m_lastEmittedTotal = total;
        emit currentPageChanged(cur, total);
    }
}

int PdfView::currentPage() const
{
    return anchor().first;
}

double PdfView::zoomFactor() const
{
    return m_scale / (96.0 / 72.0);
}

void PdfView::applyZoom(double z, const std::function<QPoint()> &scrollAfter)
{
    m_fitMode = FitMode::Custom;
    m_scale = qBound(0.25, z, 6.0) * 96.0 / 72.0;
    bumpGeneration();
    updateLayout();
    const QPoint to = scrollAfter();
    m_programmaticScroll = true;
    horizontalScrollBar()->setValue(to.x());
    verticalScrollBar()->setValue(to.y());
    m_programmaticScroll = false;
    pruneOffscreenStaleImages();
    requestPages(m_cur, true);
    if (m_next)
        requestPages(*m_next, false);
    emit zoomChanged(zoomFactor());
    viewport()->update();
}

void PdfView::setZoomFactor(double z)
{
    // In verticale resta la riga in alto, in orizzontale il centro.
    const auto [page, frac] = anchor();
    const double half = viewport()->width() / 2.0;
    const double center = (horizontalScrollBar()->value() + half) / qMax(1.0, contentWidth(m_cur));
    applyZoom(z, [&, page = page, frac = frac] {
        return QPoint(qRound(center * contentWidth(m_cur) - half), scrollYFor(m_cur, page, frac));
    });
}

void PdfView::zoomAround(double z, const QPointF &pos)
{
    if (!m_cur.id || m_cur.sizes.isEmpty()) {
        setZoomFactor(z);
        return;
    }
    ensureLayoutCache(m_cur);
    const QPointF at = pos + QPointF(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const auto it = std::upper_bound(m_cur.pageTops.begin(), m_cur.pageTops.end(), at.y());
    const int page = qMax(0, int(it - m_cur.pageTops.begin()) - 1);
    const QRectF before = pageRect(m_cur, page);
    const double fx = (at.x() - before.x()) / qMax(1.0, before.width());
    const double fy = (at.y() - before.y()) / qMax(1.0, before.height());
    applyZoom(z, [&] {
        const QRectF now = pageRect(m_cur, page);
        return QPoint(qRound(now.x() + fx * now.width() - pos.x()), qRound(now.y() + fy * now.height() - pos.y()));
    });
}

void PdfView::zoomStep(int direction)
{
    if (direction == 0)
        setFitWidth();
    else
        zoomAround(zoomFactor() * (direction > 0 ? 1.2 : 1 / 1.2), QRectF(viewport()->rect()).center());
}

void PdfView::setFitWidth()
{
    auto [page, frac] = anchor();
    m_fitMode = FitMode::FitWidth;
    applyFitWidth(m_cur.id ? m_cur : (m_next ? *m_next : m_cur));
    updateLayout();
    m_programmaticScroll = true;
    verticalScrollBar()->setValue(scrollYFor(m_cur, page, frac));
    m_programmaticScroll = false;
    pruneOffscreenStaleImages();
    requestPages(m_cur, true);
    if (m_next)
        requestPages(*m_next, false);
    emit zoomChanged(zoomFactor());
    viewport()->update();
}

void PdfView::setFitPage()
{
    auto [page, frac] = anchor();
    m_fitMode = FitMode::FitPage;
    applyFitPage(m_cur.id ? m_cur : (m_next ? *m_next : m_cur));
    updateLayout();
    m_programmaticScroll = true;
    verticalScrollBar()->setValue(scrollYFor(m_cur, page, 0.0));
    m_programmaticScroll = false;
    pruneOffscreenStaleImages();
    requestPages(m_cur, true);
    if (m_next)
        requestPages(*m_next, false);
    emit zoomChanged(zoomFactor());
    viewport()->update();
}

void PdfView::scrollToPage(int page, double fraction)
{
    m_programmaticScroll = true;
    verticalScrollBar()->setValue(scrollYFor(m_cur, page, fraction));
    m_programmaticScroll = false;
    emitPageIfChanged();
    requestPages(m_cur, true);
    viewport()->update();
}

// ---------------------------------------------------------------- ricerca asincrona nel PDF

void PdfView::searchText(const QString &query)
{
    ++m_searchGen;
    if (m_searchCancel)
        m_searchCancel->store(true, std::memory_order_relaxed);
    m_searchQuery = query;
    m_searchHits.clear();
    m_searchIndex = -1;

    if (query.isEmpty() || !m_cur.id) {
        m_searching = false;
        emit searchResultsChanged(-1, 0);
        viewport()->update();
        return;
    }

    m_searching = true;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_searchCancel = cancel;
    QMetaObject::invokeMethod(m_worker, "search", Qt::QueuedConnection, Q_ARG(int, m_cur.id),
                              Q_ARG(quint64, m_searchGen), Q_ARG(QString, query),
                              Q_ARG(std::shared_ptr<std::atomic<bool>>, cancel));
}

void PdfView::onSearchCompleted(int docId, quint64 searchGen, const QVector<PdfSearchHit> &hits)
{
    if (docId != m_cur.id || searchGen != m_searchGen)
        return;
    m_searching = false;
    m_searchHits = hits;
    if (m_searchHits.isEmpty()) {
        m_searchIndex = -1;
        emit searchResultsChanged(-1, 0);
        viewport()->update();
        return;
    }
    const int curPage = currentPage();
    auto it = std::lower_bound(m_searchHits.begin(), m_searchHits.end(), curPage,
                               [](const PdfSearchHit &h, int page) { return h.page < page; });
    const int best = (it != m_searchHits.end()) ? int(it - m_searchHits.begin()) : 0;
    scrollToSearchHit(best);
}

void PdfView::scrollToSearchHit(int index)
{
    if (m_searchHits.isEmpty())
        return;
    const int n = m_searchHits.size();
    m_searchIndex = ((index % n) + n) % n;
    const PdfSearchHit &hit = m_searchHits[m_searchIndex];
    const QRectF pr = pageRect(m_cur, hit.page);
    double targetY = pr.top();
    if (!hit.rects.isEmpty())
        targetY = pr.top() + hit.rects.first().top() * m_scale - viewport()->height() * 0.3;
    m_programmaticScroll = true;
    verticalScrollBar()->setValue(qMax(0, int(std::lround(targetY))));
    m_programmaticScroll = false;
    emitPageIfChanged();
    requestPages(m_cur, true);
    emit searchResultsChanged(m_searchIndex, n);
    viewport()->update();
}

void PdfView::nextSearchMatch()
{
    if (!m_searchHits.isEmpty())
        scrollToSearchHit(m_searchIndex + 1);
}

void PdfView::prevSearchMatch()
{
    if (!m_searchHits.isEmpty())
        scrollToSearchHit(m_searchIndex - 1);
}

void PdfView::clearSearch()
{
    ++m_searchGen;
    if (m_searchCancel)
        m_searchCancel->store(true, std::memory_order_relaxed);
    m_searchQuery.clear();
    m_searchHits.clear();
    m_searchIndex = -1;
    m_searching = false;
    emit searchResultsChanged(-1, 0);
    viewport()->update();
}

// ---------------------------------------------------------------- selezione testo (Qt PDF 6.4)

void PdfView::clearSelection()
{
    const bool had = !m_selectedText.isEmpty() || !m_selectedBounds.isEmpty();
    m_selecting = false;
    m_selPage = -1;
    m_selectedText.clear();
    m_selectedBounds.clear();
    if (had) {
        emit selectionChanged(false);
        viewport()->update();
    }
}

void PdfView::copySelection()
{
    if (!m_selectedText.isEmpty() && QApplication::clipboard())
        QApplication::clipboard()->setText(m_selectedText);
}

bool PdfView::pointToPagePt(const QPointF &viewportPos, int &outPage, QPointF &outPt) const
{
    if (!m_cur.id || m_cur.sizes.isEmpty())
        return false;
    const double cx = viewportPos.x() + horizontalScrollBar()->value();
    const double cy = viewportPos.y() + verticalScrollBar()->value();
    auto [first, last] = visibleRange(m_cur, verticalScrollBar()->value());
    for (int i = first; i <= last; ++i) {
        const QRectF r = pageRect(m_cur, i);
        if (r.contains(cx, cy)) {
            outPage = i;
            outPt = QPointF((cx - r.left()) / m_scale, (cy - r.top()) / m_scale);
            return true;
        }
    }
    return false;
}

void PdfView::requestSourceAt(const QPointF &viewportPos)
{
    int page = -1;
    QPointF pt;
    if (!pointToPagePt(viewportPos, page, pt))
        return;
    QMetaObject::invokeMethod(m_worker, "findWord", Qt::QueuedConnection, Q_ARG(int, m_cur.id),
                              Q_ARG(quint64, ++m_clickGen), Q_ARG(int, page), Q_ARG(QPointF, pt));
}

void PdfView::requestSelectionAt(int page, QPointF startPt, QPointF endPt)
{
    if (!m_cur.id || page < 0 || page >= m_cur.sizes.size())
        return;
    const quint64 gen = ++m_selGen;
    QMetaObject::invokeMethod(m_worker, "selectText", Qt::QueuedConnection, Q_ARG(int, m_cur.id),
                              Q_ARG(quint64, gen), Q_ARG(int, page), Q_ARG(QPointF, startPt), Q_ARG(QPointF, endPt));
}

void PdfView::onTextSelected(int docId, quint64 selGen, int page, const QString &text, const QList<QPolygonF> &bounds)
{
    if (docId != m_cur.id || selGen != m_selGen)
        return;
    m_selPage = page;
    m_selectedText = text;
    m_selectedBounds = bounds;
    emit selectionChanged(!m_selectedText.isEmpty());
    viewport()->update();
}

// ---------------------------------------------------------------- SyncTeX & eventi

void PdfView::highlightPdfRect(int page1Based, const QRectF &pdfPointRect, bool forceScroll)
{
    const int page0 = page1Based - 1;
    if (!m_cur.id || page0 < 0 || page0 >= m_cur.sizes.size())
        return;
    m_highlightPage = page0;
    m_highlightPdfRect = pdfPointRect;
    m_highlightTimer.start(2200);
    // Lo scorrimento manuale ha precedenza sul movimento automatico (spec §6).
    if (forceScroll || !m_manualScrollRecently) {
        const QRectF pr = pageRect(m_cur, page0);
        const double targetY = pr.top() + pdfPointRect.top() * m_scale - viewport()->height() * 0.3;
        m_programmaticScroll = true;
        verticalScrollBar()->setValue(qMax(0, int(std::lround(targetY))));
        m_programmaticScroll = false;
        emitPageIfChanged();
        requestPages(m_cur, true);
    }
    viewport()->update();
}

void PdfView::resizeEvent(QResizeEvent *e)
{
    QAbstractScrollArea::resizeEvent(e);
    auto [page, frac] = anchor();
    if (m_cur.id) {
        if (m_fitMode == FitMode::FitWidth)
            applyFitWidth(m_cur);
        else if (m_fitMode == FitMode::FitPage)
            applyFitPage(m_cur);
    }
    updateLayout();
    if (m_cur.id) {
        m_programmaticScroll = true;
        verticalScrollBar()->setValue(scrollYFor(m_cur, page, frac));
        m_programmaticScroll = false;
        pruneOffscreenStaleImages();
    }
    requestPages(m_cur, true);
    if (m_next)
        requestPages(*m_next, false);
}

void PdfView::scrollContentsBy(int dx, int dy)
{
    if (!m_programmaticScroll && (dx != 0 || dy != 0)) {
        m_manualScrollRecently = true;
        m_manualScrollTimer.start(2500);
    }
    emitPageIfChanged();
    requestPages(m_cur, true);
    if (m_next)
        requestPages(*m_next, false);
    scheduleTrim();
    viewport()->update();
}

bool PdfView::viewportEvent(QEvent *e)
{
    // Pizzico con due dita sul touchpad.
    if (e->type() == QEvent::NativeGesture) {
        auto *g = static_cast<QNativeGestureEvent *>(e);
        if (g->gestureType() == Qt::ZoomNativeGesture) {
            zoomAround(zoomFactor() * qBound(0.5, 1.0 + g->value(), 2.0), g->position());
            e->accept();
            return true;
        }
    }
    return QAbstractScrollArea::viewportEvent(e);
}

void PdfView::wheelEvent(QWheelEvent *e)
{
    if (e->modifiers() & Qt::ControlModifier) {
        const double steps = e->angleDelta().y() / 120.0;
        zoomAround(zoomFactor() * std::pow(1.1, steps), e->position());
        e->accept();
        return;
    }
    m_manualScrollRecently = true;
    m_manualScrollTimer.start(2500);
    QAbstractScrollArea::wheelEvent(e);
}

void PdfView::keyPressEvent(QKeyEvent *e)
{
    if (e->modifiers() & Qt::ControlModifier) {
        if (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal) {
            zoomStep(1);
            return;
        }
        if (e->key() == Qt::Key_Minus) {
            zoomStep(-1);
            return;
        }
        if (e->key() == Qt::Key_0) {
            zoomStep(0);
            return;
        }
        if (e->key() == Qt::Key_C && !m_selectedText.isEmpty()) {
            copySelection();
            return;
        }
        if (e->key() == Qt::Key_A && m_textSelectionEnabled && m_cur.id) {
            selectAllOnPage();
            return;
        }
    }
    QAbstractScrollArea::keyPressEvent(e);
}

void PdfView::mousePressEvent(QMouseEvent *e)
{
    m_clickStart.reset();
    if (e->button() == Qt::LeftButton && m_cur.id) {
        int page = -1;
        QPointF pt;
        if (pointToPagePt(e->position(), page, pt)) {
            if (e->modifiers() & Qt::ControlModifier) {
                requestSourceAt(e->position());
                e->accept();
                return;
            }
            if (m_textSelectionEnabled) {
                m_selecting = true;
                m_selPage = page;
                m_selStartPt = pt;
                m_selEndPt = pt;
                clearSelection();
                m_selecting = true;
                m_selPage = page;
                e->accept();
                return;
            }
            if (e->modifiers() == Qt::NoModifier) {
                m_clickStart = e->position();
                e->accept();
                return;
            }
        } else if (m_textSelectionEnabled) {
            clearSelection();
        }
    }
    QAbstractScrollArea::mousePressEvent(e);
}

void PdfView::mouseMoveEvent(QMouseEvent *e)
{
    if (m_selecting && m_textSelectionEnabled && m_cur.id && m_selPage >= 0 && m_selPage < m_cur.sizes.size()) {
        const QRectF r = pageRect(m_cur, m_selPage);
        const double cx = e->position().x() + horizontalScrollBar()->value();
        const double cy = e->position().y() + verticalScrollBar()->value();
        m_selEndPt = QPointF(qBound(0.0, (cx - r.left()) / m_scale, m_cur.sizes[m_selPage].width()),
                             qBound(0.0, (cy - r.top()) / m_scale, m_cur.sizes[m_selPage].height()));
        if (!m_selThrottle.isActive())
            m_selThrottle.start();
        e->accept();
        return;
    }
    if (m_textSelectionEnabled && m_cur.id) {
        int page = -1;
        QPointF pt;
        viewport()->setCursor(pointToPagePt(e->position(), page, pt) ? Qt::IBeamCursor : Qt::ArrowCursor);
    } else {
        viewport()->unsetCursor();
    }
    QAbstractScrollArea::mouseMoveEvent(e);
}

void PdfView::mouseReleaseEvent(QMouseEvent *e)
{
    if (m_clickStart && e->button() == Qt::LeftButton) {
        const QPointF start = *m_clickStart;
        m_clickStart.reset();
        if ((e->position() - start).manhattanLength() < QApplication::startDragDistance())
            requestSourceAt(start);
        e->accept();
        return;
    }
    if (m_selecting && e->button() == Qt::LeftButton) {
        m_selecting = false;
        m_selThrottle.stop();
        if (m_cur.id && m_selPage >= 0 && m_selPage < m_cur.sizes.size()) {
            const QRectF r = pageRect(m_cur, m_selPage);
            const double cx = e->position().x() + horizontalScrollBar()->value();
            const double cy = e->position().y() + verticalScrollBar()->value();
            m_selEndPt = QPointF(qBound(0.0, (cx - r.left()) / m_scale, m_cur.sizes[m_selPage].width()),
                                 qBound(0.0, (cy - r.top()) / m_scale, m_cur.sizes[m_selPage].height()));
            if ((m_selEndPt - m_selStartPt).manhattanLength() > 2.0)
                requestSelectionAt(m_selPage, m_selStartPt, m_selEndPt);
        }
        e->accept();
        return;
    }
    QAbstractScrollArea::mouseReleaseEvent(e);
}

void PdfView::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && m_cur.id) {
        int page = -1;
        QPointF pt;
        if (pointToPagePt(e->position(), page, pt)) {
            m_selecting = false;
            m_clickStart.reset();
            m_selThrottle.stop();
            clearSelection();
            requestSourceAt(e->position());
            e->accept();
            return;
        }
    }
    QAbstractScrollArea::mouseDoubleClickEvent(e);
}

void PdfView::selectAllOnPage(int page0)
{
    if (!m_textSelectionEnabled || !m_cur.id || m_cur.sizes.isEmpty())
        return;
    const int page = (page0 >= 0 && page0 < m_cur.sizes.size()) ? page0 : currentPage();
    if (page < 0 || page >= m_cur.sizes.size())
        return;
    m_selPage = page;
    const quint64 gen = ++m_selGen;
    QMetaObject::invokeMethod(m_worker, "selectAllOnPage", Qt::QueuedConnection, Q_ARG(int, m_cur.id),
                              Q_ARG(quint64, gen), Q_ARG(int, page));
}

void PdfView::contextMenuEvent(QContextMenuEvent *e)
{
    if (!m_cur.id)
        return;
    int page = -1;
    QPointF pt;
    const QPointF vpPos = viewport()->mapFrom(this, e->pos());
    const bool onPage = pointToPagePt(vpPos, page, pt);

    QMenu menu(this);
    QAction *copyAct = menu.addAction(tr("Copia"), this, &PdfView::copySelection);
    copyAct->setShortcut(QKeySequence::Copy);
    copyAct->setEnabled(!m_selectedText.isEmpty());

    if (m_textSelectionEnabled) {
        QAction *selAllAct = menu.addAction(tr("Seleziona tutta la pagina"), this,
                                            [this, targetPage = onPage ? page : -1] { selectAllOnPage(targetPage); });
        selAllAct->setShortcut(QKeySequence::SelectAll);
    }

    if (isSignalConnected(QMetaMethod::fromSignal(&PdfView::syncTexClicked)) && onPage) {
        menu.addSeparator();
        menu.addAction(tr("Vai al sorgente (SyncTeX)"), this, [this, vpPos] { requestSourceAt(vpPos); });
    }
    menu.exec(e->globalPos());
    e->accept();
}

void PdfView::paintEvent(QPaintEvent *)
{
    const ThemePalette &pal = ThemeManager::instance().palette();
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), pal.pdfFrameBg);
    if (!m_cur.id) {
        p.setPen(pal.pdfFrameFg);
        const QString text = m_placeholder.isEmpty() ? tr("Il PDF comparirà qui dopo la prima compilazione.")
                                                     : m_placeholder;
        p.drawText(viewport()->rect().adjusted(24, 24, -24, -24), Qt::AlignCenter | Qt::TextWordWrap, text);
        return;
    }
    const int sx = horizontalScrollBar()->value();
    const int sy = verticalScrollBar()->value();
    auto [first, last] = visibleRange(m_cur, sy);
    const QTransform toDevice = p.deviceTransform();
    const QTransform fromDevice = toDevice.inverted();
    for (int i = first; i <= last; ++i) {
        QRectF r = pageRect(m_cur, i).translated(-sx, -sy);
        auto it = m_cur.images.constFind(i);
        // Immagine della misura giusta: la si appoggia sui pixel fisici dello schermo, uno a uno. A una
        // posizione frazionaria verrebbe ricampionata, cioè sfocata (e il ridisegno costerebbe di più).
        // Solo le immagini provvisorie, durante uno zoom, vengono ridimensionate.
        const bool exact = it != m_cur.images.constEnd() && it->size() == pixelSizeFor(m_cur, i);
        if (exact) {
            const QPointF corner = toDevice.map(r.topLeft());
            r = fromDevice.mapRect(QRectF(QPointF(std::round(corner.x()), std::round(corner.y())), QSizeF(it->size())));
        }
        p.setRenderHint(QPainter::SmoothPixmapTransform, !exact);
        if (it != m_cur.images.constEnd()) {
            if (m_invertPages) {
                auto invIt = m_cur.invertedImages.constFind(i);
                if (invIt == m_cur.invertedImages.constEnd() || invIt->size() != it->size()) {
                    QImage composed(it->size(), QImage::Format_RGB32);
                    composed.fill(Qt::white);
                    {
                        QPainter cp(&composed);
                        cp.drawImage(0, 0, *it);
                    }
                    composed.invertPixels(QImage::InvertRgb);
                    if (invIt != m_cur.invertedImages.constEnd())
                        m_cur.cachedBytes -= invIt->sizeInBytes();
                    m_cur.invertedImages.insert(i, composed);
                    m_cur.cachedBytes += composed.sizeInBytes();
                    evict();
                    invIt = m_cur.invertedImages.constFind(i);
                }
                if (invIt != m_cur.invertedImages.constEnd())
                    p.drawImage(r, *invIt);
            } else {
                p.drawImage(r, *it);
            }
        } else {
            p.fillRect(r, m_invertPages ? QColor("#181b20") : Qt::white);
        }

        // Evidenziazione risultati ricerca nel PDF — ricerca binaria O(log H + visibili)
        if (!m_searchHits.isEmpty()) {
            auto hitIt = std::lower_bound(m_searchHits.constBegin(), m_searchHits.constEnd(), i,
                                          [](const PdfSearchHit &h, int page) { return h.page < page; });
            if (hitIt != m_searchHits.constEnd() && hitIt->page == i) {
                const QColor allFill = pal.isDark ? QColor(227, 179, 65, 90) : QColor(234, 179, 8, 95);
                const QColor curFill = pal.isDark ? QColor(249, 115, 22, 145) : QColor(234, 88, 12, 145);
                for (int hi = int(hitIt - m_searchHits.constBegin());
                     hi < m_searchHits.size() && m_searchHits[hi].page == i; ++hi) {
                    const bool isCur = (hi == m_searchIndex);
                    p.setPen(isCur ? QPen(QColor("#ea580c"), 1.5) : Qt::NoPen);
                    p.setBrush(isCur ? curFill : allFill);
                    for (const QRectF &pr : m_searchHits[hi].rects) {
                        const QRectF sr(r.left() + pr.left() * m_scale, r.top() + pr.top() * m_scale,
                                        qMax(4.0, pr.width() * m_scale), qMax(4.0, pr.height() * m_scale));
                        p.drawRect(sr);
                    }
                }
                p.setBrush(Qt::NoBrush);
            }
        }

        // Evidenziazione selezione testo
        if (i == m_selPage && !m_selectedBounds.isEmpty()) {
            QColor selCol = pal.accentBg;
            selCol.setAlpha(95);
            p.setPen(Qt::NoPen);
            p.setBrush(selCol);
            for (const QPolygonF &poly : m_selectedBounds) {
                QPolygonF mapped;
                mapped.reserve(poly.size());
                for (const QPointF &pt : poly)
                    mapped << QPointF(r.left() + pt.x() * m_scale, r.top() + pt.y() * m_scale);
                p.drawPolygon(mapped);
            }
            p.setBrush(Qt::NoBrush);
        }

        // Evidenziazione SyncTeX forward
        if (i == m_highlightPage && !m_highlightPdfRect.isNull()) {
            QRectF hr(r.left() + m_highlightPdfRect.left() * m_scale,
                      r.top() + m_highlightPdfRect.top() * m_scale,
                      qMax(24.0, m_highlightPdfRect.width() * m_scale),
                      qMax(14.0, m_highlightPdfRect.height() * m_scale));
            QColor fill = pal.accentBg;
            fill.setAlpha(75);
            p.fillRect(hr, fill);
            p.setPen(QPen(pal.accentBg, 2));
            p.drawRect(hr);
        }
    }
    if (m_justSwapped) {
        const quint64 rev = *m_justSwapped;
        m_justSwapped.reset();
        const double now = Clock::nowMs();
        TimingLog::instance().record("visible", {{"rev", qint64(rev)},
                                                 {"total_ms", m_cur.editedAt > 0 ? now - m_cur.editedAt : -1.0},
                                                 {"open_ms", m_cur.openMs},
                                                 {"render_ms", m_renderMsForSwap},
                                                 {"handover_ms", now - m_cur.requestedAt}});
        m_renderMsForSwap = 0;
        emit revisionShown(rev, m_swapEditedAt, now);
    }
}
