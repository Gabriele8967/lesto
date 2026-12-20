#include "PdfView.h"

#include "Clock.h"
#include "TimingLog.h"

#include <QJsonObject>
#include <QKeyEvent>
#include <QPainter>
#include <QPdfDocument>
#include <QScrollBar>
#include <QWheelEvent>

#include <cmath>

// ---------------------------------------------------------------- lavoratore

PdfRenderWorker::PdfRenderWorker(std::shared_ptr<std::atomic<quint64>> generation)
    : m_generation(std::move(generation))
{
}

PdfRenderWorker::~PdfRenderWorker()
{
    qDeleteAll(m_docs);
}

void PdfRenderWorker::open(int docId, const QString &path)
{
    const double t0 = Clock::nowMs();
    auto *doc = new QPdfDocument(this);
    const QPdfDocument::Error err = doc->load(path);
    QVector<QSizeF> sizes;
    QString error;
    if (err != QPdfDocument::Error::None || doc->pageCount() <= 0) {
        error = QStringLiteral("Impossibile aprire il PDF (codice %1)").arg(int(err));
        delete doc;
    } else {
        sizes.reserve(doc->pageCount());
        for (int i = 0; i < doc->pageCount(); ++i)
            sizes << doc->pagePointSize(i);
        m_docs.insert(docId, doc);
    }
    emit opened(docId, sizes, error, Clock::nowMs() - t0);
}

void PdfRenderWorker::render(int docId, int page, QSize pixelSize, quint64 generation)
{
    // Richiesta superata da un cambio di zoom: non serve più.
    if (generation < m_generation->load())
        return;
    QPdfDocument *doc = m_docs.value(docId);
    if (!doc)
        return;
    const double t0 = Clock::nowMs();
    QPdfDocumentRenderOptions opts;
    opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    QImage img = doc->render(page, pixelSize, opts);
    emit rendered(docId, page, img, generation, Clock::nowMs() - t0);
}

void PdfRenderWorker::close(int docId)
{
    delete m_docs.take(docId);
}

// ---------------------------------------------------------------- vista

PdfView::PdfView(QWidget *parent)
    : QAbstractScrollArea(parent), m_generation(std::make_shared<std::atomic<quint64>>(1))
{
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setAutoFillBackground(false);
    verticalScrollBar()->setSingleStep(40);
    horizontalScrollBar()->setSingleStep(40);

    m_worker = new PdfRenderWorker(m_generation);
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &PdfRenderWorker::opened, this, &PdfView::onOpened);
    connect(m_worker, &PdfRenderWorker::rendered, this, &PdfView::onRendered);
    m_thread.setObjectName("pdf-render");
    m_thread.start();
}

PdfView::~PdfView()
{
    m_thread.quit();
    m_thread.wait();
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

void PdfView::showRevision(const QString &pdfPath, quint64 rev, double editedAt)
{
    // Una revisione più vecchia di quella mostrata (o in arrivo) non deve sovrascriverla.
    if (m_cur.id && rev < m_cur.rev)
        return;
    if (m_next && rev < m_next->rev)
        return;
    if (m_next) {
        // La revisione in attesa è superata: la abbandoniamo.
        QMetaObject::invokeMethod(m_worker, "close", Qt::QueuedConnection, Q_ARG(int, m_next->id));
    }
    Doc d;
    d.id = ++m_nextId;
    d.rev = rev;
    d.editedAt = editedAt;
    d.requestedAt = Clock::nowMs();
    m_next = d;
    QMetaObject::invokeMethod(m_worker, "open", Qt::QueuedConnection, Q_ARG(int, d.id), Q_ARG(QString, pdfPath));
}

void PdfView::onOpened(int docId, const QVector<QSizeF> &sizes, const QString &error, double ms)
{
    if (!m_next || m_next->id != docId) {
        QMetaObject::invokeMethod(m_worker, "close", Qt::QueuedConnection, Q_ARG(int, docId));
        return;
    }
    if (!error.isEmpty()) {
        const quint64 rev = m_next->rev;
        m_next.reset();
        emit loadFailed(rev, error);
        return;
    }
    m_next->sizes = sizes;
    m_next->openMs = ms;
    if (!m_cur.id || m_fitWidth)
        applyFitWidth(*m_next);
    requestPages(*m_next, false);
    maybeSwap();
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
    if (generation < m_generation->load())
        return;
    d->inflight.remove(page);
    d->images.insert(page, image);
    if (d == &m_cur) {
        evict();
        viewport()->update();
    } else {
        m_renderMsForSwap += ms;
        maybeSwap();
    }
}

QPair<int, double> PdfView::anchor() const
{
    if (!m_cur.id || m_cur.sizes.isEmpty())
        return {0, 0};
    const int y = verticalScrollBar()->value();
    for (int i = 0; i < m_cur.sizes.size(); ++i) {
        QRectF r = pageRect(m_cur, i);
        if (r.bottom() + kGap > y) {
            double frac = r.height() > 0 ? (y - r.top()) / r.height() : 0;
            return {i, frac};
        }
    }
    return {int(m_cur.sizes.size()) - 1, 0};
}

int PdfView::scrollYFor(const Doc &doc, int page, double fraction) const
{
    if (doc.sizes.isEmpty())
        return 0;
    page = qBound(0, page, int(doc.sizes.size()) - 1);
    QRectF r = pageRect(doc, page);
    return int(std::lround(r.top() + fraction * r.height()));
}

void PdfView::maybeSwap()
{
    if (!m_next || m_next->sizes.isEmpty())
        return;
    auto [page, frac] = anchor();
    const int y = scrollYFor(*m_next, page, frac);
    auto [first, last] = visibleRange(*m_next, y);
    for (int p = first; p <= last; ++p) {
        auto it = m_next->images.constFind(p);
        if (it == m_next->images.constEnd() || it->size() != pixelSizeFor(*m_next, p))
            return; // la vecchia pagina resta finché la nuova non è pronta
    }
    const int oldId = m_cur.id;
    m_cur = std::move(*m_next);
    m_next.reset();
    if (oldId)
        QMetaObject::invokeMethod(m_worker, "close", Qt::QueuedConnection, Q_ARG(int, oldId));
    m_placeholder.clear();
    updateLayout();
    verticalScrollBar()->setValue(y);
    m_justSwapped = m_cur.rev;
    m_swapEditedAt = m_cur.editedAt;
    requestPages(m_cur, true);
    viewport()->update();
}

QRectF PdfView::pageRect(const Doc &doc, int page) const
{
    double y = kGap;
    for (int i = 0; i < page; ++i)
        y += doc.sizes.at(i).height() * m_scale + kGap;
    const QSizeF s = doc.sizes.at(page) * m_scale;
    const double cw = contentWidth(doc);
    const double x = (cw - s.width()) / 2.0;
    return QRectF(x, y, s.width(), s.height());
}

double PdfView::contentHeight(const Doc &doc) const
{
    double h = kGap;
    for (const QSizeF &s : doc.sizes)
        h += s.height() * m_scale + kGap;
    return h;
}

double PdfView::contentWidth(const Doc &doc) const
{
    double w = 0;
    for (const QSizeF &s : doc.sizes)
        w = qMax(w, s.width() * m_scale);
    return qMax<double>(w + 2 * kGap, viewport()->width());
}

QPair<int, int> PdfView::visibleRange(const Doc &doc, int scrollY) const
{
    if (doc.sizes.isEmpty())
        return {0, -1};
    const int h = viewport()->height();
    int first = -1, last = -1;
    double y = kGap;
    for (int i = 0; i < doc.sizes.size(); ++i) {
        const double ph = doc.sizes.at(i).height() * m_scale;
        if (y + ph >= scrollY && y <= scrollY + h) {
            if (first < 0)
                first = i;
            last = i;
        } else if (y > scrollY + h) {
            break;
        }
        y += ph + kGap;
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
    const int y = (&doc == &m_cur) ? verticalScrollBar()->value()
                                   : scrollYFor(doc, anchor().first, anchor().second);
    auto [first, last] = visibleRange(doc, y);
    if (prefetch) {
        first = qMax(0, first - 1);
        last = qMin(int(doc.sizes.size()) - 1, last + 1);
    }
    const quint64 gen = m_generation->load();
    // Prima le pagine visibili, poi quelle vicine.
    QVector<int> order;
    auto [vf, vl] = visibleRange(doc, y);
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
    // Rimuove prima le pagine più lontane da quelle visibili.
    QList<int> pages = m_cur.images.keys();
    std::sort(pages.begin(), pages.end(), [&](int a, int b) {
        auto dist = [&](int p) { return p < first ? first - p : p > last ? p - last : 0; };
        return dist(a) > dist(b);
    });
    for (int p : pages) {
        if (cachedImageBytes() <= kMemoryBudget || (p >= first && p <= last))
            break;
        m_cur.images.remove(p);
    }
}

qint64 PdfView::cachedImageBytes() const
{
    qint64 total = 0;
    for (const QImage &img : m_cur.images)
        total += img.sizeInBytes();
    if (m_next)
        for (const QImage &img : m_next->images)
            total += img.sizeInBytes();
    return total;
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

void PdfView::bumpGeneration()
{
    m_generation->fetch_add(1);
    m_cur.inflight.clear();
    if (m_next)
        m_next->inflight.clear();
}

int PdfView::currentPage() const
{
    return anchor().first;
}

double PdfView::zoomFactor() const
{
    return m_scale / (96.0 / 72.0);
}

void PdfView::setZoomFactor(double z)
{
    z = qBound(0.25, z, 6.0);
    auto [page, frac] = anchor();
    m_fitWidth = false;
    m_scale = z * 96.0 / 72.0;
    bumpGeneration();
    updateLayout();
    verticalScrollBar()->setValue(scrollYFor(m_cur, page, frac));
    requestPages(m_cur, true);
    if (m_next)
        requestPages(*m_next, false);
    viewport()->update();
}

void PdfView::setFitWidth()
{
    auto [page, frac] = anchor();
    m_fitWidth = true;
    applyFitWidth(m_cur.id ? m_cur : (m_next ? *m_next : m_cur));
    updateLayout();
    verticalScrollBar()->setValue(scrollYFor(m_cur, page, frac));
    requestPages(m_cur, true);
    viewport()->update();
}

void PdfView::scrollToPage(int page, double fraction)
{
    verticalScrollBar()->setValue(scrollYFor(m_cur, page, fraction));
}

void PdfView::resizeEvent(QResizeEvent *e)
{
    QAbstractScrollArea::resizeEvent(e);
    auto [page, frac] = anchor();
    if (m_fitWidth && m_cur.id)
        applyFitWidth(m_cur);
    updateLayout();
    if (m_cur.id)
        verticalScrollBar()->setValue(scrollYFor(m_cur, page, frac));
    requestPages(m_cur, true);
}

void PdfView::scrollContentsBy(int, int)
{
    requestPages(m_cur, true);
    viewport()->update();
}

void PdfView::wheelEvent(QWheelEvent *e)
{
    if (e->modifiers() & Qt::ControlModifier) {
        const double steps = e->angleDelta().y() / 120.0;
        setZoomFactor(zoomFactor() * std::pow(1.1, steps));
        e->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(e);
}

void PdfView::keyPressEvent(QKeyEvent *e)
{
    if (e->modifiers() & Qt::ControlModifier) {
        if (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal) {
            setZoomFactor(zoomFactor() * 1.2);
            return;
        }
        if (e->key() == Qt::Key_Minus) {
            setZoomFactor(zoomFactor() / 1.2);
            return;
        }
        if (e->key() == Qt::Key_0) {
            setFitWidth();
            return;
        }
    }
    QAbstractScrollArea::keyPressEvent(e);
}

void PdfView::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), QColor(0x5a, 0x5d, 0x63));
    if (!m_cur.id) {
        p.setPen(QColor(0xf0, 0xf0, 0xf0));
        const QString text = m_placeholder.isEmpty() ? tr("Il PDF comparirà qui dopo la prima compilazione.")
                                                     : m_placeholder;
        p.drawText(viewport()->rect().adjusted(24, 24, -24, -24), Qt::AlignCenter | Qt::TextWordWrap, text);
        return;
    }
    const int sx = horizontalScrollBar()->value();
    const int sy = verticalScrollBar()->value();
    auto [first, last] = visibleRange(m_cur, sy);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    for (int i = first; i <= last; ++i) {
        QRectF r = pageRect(m_cur, i).translated(-sx, -sy);
        auto it = m_cur.images.constFind(i);
        if (it != m_cur.images.constEnd()) {
            p.drawImage(r, *it);
        } else {
            p.fillRect(r, Qt::white);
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
