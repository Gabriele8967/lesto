#include "ImageDocumentTab.h"

#include "ThemeManager.h"

#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSvgRenderer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>
#include <sys/stat.h>

namespace {

constexpr double kMinZoom = 0.05;
constexpr double kMaxZoom = 16.0;
constexpr double kZoomStepFactor = 1.25;

QString formatFileSize(qint64 bytes)
{
    if (bytes < 0)
        return {};
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QStringLiteral("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 2);
}

} // namespace

// ------------------------------------------------------------------ Canvas

class ImageDocumentTab::Canvas final : public QWidget {
public:
    explicit Canvas(ImageDocumentTab *owner, QWidget *parent = nullptr)
        : QWidget(parent), m_owner(owner)
    {
        setAttribute(Qt::WA_OpaquePaintEvent, false);
    }

protected:
    void paintEvent(QPaintEvent *e) override
    {
        QPainter p(this);
        const ThemePalette &pal = ThemeManager::instance().palette();
        p.fillRect(rect(), pal.pdfFrameBg);
        if (!m_owner || !m_owner->m_loaded || m_owner->m_imageSize.isEmpty())
            return;

        const QSize drawn(qMax(1, qRound(m_owner->m_imageSize.width() * m_owner->m_zoom)),
                          qMax(1, qRound(m_owner->m_imageSize.height() * m_owner->m_zoom)));
        const int x = qMax(0, (width() - drawn.width()) / 2);
        const int y = qMax(0, (height() - drawn.height()) / 2);
        const QRect target(x, y, drawn.width(), drawn.height());

        const bool hasAlpha = m_owner->m_isSvg || m_owner->m_image.hasAlphaChannel();
        if (hasAlpha) {
            const bool isDark = pal.pdfFrameBg.lightness() < 128;
            const QColor c1 = isDark ? QColor(0x2d, 0x31, 0x39) : QColor(0xee, 0xee, 0xee);
            const QColor c2 = isDark ? QColor(0x23, 0x27, 0x2e) : QColor(0xd8, 0xd8, 0xd8);
            constexpr int tile = 10;
            p.save();
            p.setClipRect(target);
            // Solo la parte visibile: a zoom alto l'immagine intera avrebbe milioni di riquadri.
            const QRect vis = target.intersected(e->rect());
            p.fillRect(vis, c1);
            const int firstRow = (vis.top() - target.top()) / tile;
            const int firstCol = (vis.left() - target.left()) / tile;
            for (int row = firstRow; target.top() + row * tile <= vis.bottom(); ++row) {
                for (int col = firstCol + ((firstCol + row) % 2 == 0 ? 0 : 1);
                     target.left() + col * tile <= vis.right(); col += 2)
                    p.fillRect(QRect(target.left() + col * tile, target.top() + row * tile, tile, tile), c2);
            }
            p.restore();
        }

        if (m_owner->m_isSvg) {
            p.setRenderHint(QPainter::Antialiasing, true);
            m_owner->m_svg->render(&p, QRectF(target));
        } else {
            p.setRenderHint(QPainter::SmoothPixmapTransform, m_owner->m_zoom <= 3.0);
            p.drawImage(target, m_owner->m_image);
        }

        p.setPen(pal.border);
        p.drawRect(target.adjusted(0, 0, -1, -1));
    }

private:
    ImageDocumentTab *m_owner = nullptr;
};

// ------------------------------------------------------------------ ImageDocumentTab

ImageDocumentTab::ImageDocumentTab(const QString &filePath, QWidget *parent)
    : QWidget(parent), m_filePath(filePath)
{
    setObjectName(QStringLiteral("ImageDocumentTab"));
    setFocusPolicy(Qt::StrongFocus);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Barra controlli: zoom, Adatta, 100%, info dimensioni/formato
    m_toolbar = new QWidget;
    auto *tb = new QHBoxLayout(m_toolbar);
    tb->setContentsMargins(10, 4, 10, 4);
    tb->setSpacing(6);

    m_zoomOutBtn = new QToolButton;
    m_zoomOutBtn->setText(QStringLiteral("−"));
    m_zoomOutBtn->setToolTip(tr("Riduci zoom (Ctrl+−)"));
    connect(m_zoomOutBtn, &QToolButton::clicked, this, [this] { zoomStep(-1); });
    tb->addWidget(m_zoomOutBtn);

    m_zoomLabel = new QLabel(QStringLiteral("100%"));
    m_zoomLabel->setMinimumWidth(46);
    m_zoomLabel->setAlignment(Qt::AlignCenter);
    tb->addWidget(m_zoomLabel);

    m_zoomInBtn = new QToolButton;
    m_zoomInBtn->setText(QStringLiteral("+"));
    m_zoomInBtn->setToolTip(tr("Ingrandisci zoom (Ctrl++)"));
    connect(m_zoomInBtn, &QToolButton::clicked, this, [this] { zoomStep(1); });
    tb->addWidget(m_zoomInBtn);

    m_fitBtn = new QToolButton;
    m_fitBtn->setText(tr("Adatta"));
    m_fitBtn->setCheckable(true);
    m_fitBtn->setChecked(true);
    m_fitBtn->setToolTip(tr("Adatta l'immagine alla finestra (Ctrl+0)"));
    connect(m_fitBtn, &QToolButton::clicked, this, &ImageDocumentTab::setFitToWindow);
    tb->addWidget(m_fitBtn);

    m_actualSizeBtn = new QToolButton;
    m_actualSizeBtn->setText(QStringLiteral("100%"));
    m_actualSizeBtn->setToolTip(tr("Dimensione reale 1:1 (Ctrl+1)"));
    connect(m_actualSizeBtn, &QToolButton::clicked, this, &ImageDocumentTab::setActualSize);
    tb->addWidget(m_actualSizeBtn);

    tb->addStretch(1);

    m_infoLabel = new QLabel;
    tb->addWidget(m_infoLabel);

    m_openAsTextBtn = new QToolButton;
    m_openAsTextBtn->setText(tr("Modifica sorgente"));
    m_openAsTextBtn->setToolTip(tr("Apri il sorgente SVG nell'editor"));
    m_openAsTextBtn->hide();
    connect(m_openAsTextBtn, &QToolButton::clicked, this, &ImageDocumentTab::openAsReadOnlyTextRequested);
    tb->addWidget(m_openAsTextBtn);

    root->addWidget(m_toolbar);

    // Banner errore (immagine corrotta o non supportata)
    m_errorBar = new QWidget;
    auto *eb = new QHBoxLayout(m_errorBar);
    eb->setContentsMargins(10, 6, 10, 6);
    eb->setSpacing(8);
    m_errorLabel = new QLabel;
    m_errorLabel->setWordWrap(true);
    eb->addWidget(m_errorLabel, 1);
    m_errorOpenTextBtn = new QPushButton(tr("Apri comunque come testo (sola lettura)"));
    connect(m_errorOpenTextBtn, &QPushButton::clicked, this, &ImageDocumentTab::openAsReadOnlyTextRequested);
    eb->addWidget(m_errorOpenTextBtn);
    m_errorBar->hide();
    root->addWidget(m_errorBar);

    // Area scrollabile con canvas centrato
    m_scroll = new QScrollArea;
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setAlignment(Qt::AlignCenter);
    m_scroll->setWidgetResizable(false);
    m_canvas = new Canvas(this);
    m_scroll->setWidget(m_canvas);
    m_scroll->viewport()->installEventFilter(this);
    m_canvas->installEventFilter(this);
    root->addWidget(m_scroll, 1);

    m_reloadDebounce.setSingleShot(true);
    m_reloadDebounce.setInterval(120);
    connect(&m_reloadDebounce, &QTimer::timeout, this, &ImageDocumentTab::reloadFromDisk);

    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &) {
        watchPath();
        if (hasDiskFileChanged())
            m_reloadDebounce.start();
    });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &) {
        if (QFileInfo::exists(m_filePath)) {
            watchPath();
            if (hasDiskFileChanged())
                m_reloadDebounce.start();
        }
    });

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &ImageDocumentTab::applyTheme);
    applyTheme();
    watchPath();
    reloadFromDisk();
}

void ImageDocumentTab::watchPath()
{
    if (!m_watcher.files().isEmpty())
        m_watcher.removePaths(m_watcher.files());
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    if (m_filePath.isEmpty())
        return;
    if (QFileInfo::exists(m_filePath))
        m_watcher.addPath(m_filePath);
    const QString parentDir = QFileInfo(m_filePath).absolutePath();
    if (!parentDir.isEmpty() && QFileInfo::exists(parentDir))
        m_watcher.addPath(parentDir);
}

void ImageDocumentTab::setFilePath(const QString &newPath)
{
    if (m_filePath == newPath)
        return;
    m_filePath = newPath;
    watchPath();
    recordLoadedFileStat();
}

bool ImageDocumentTab::hasDiskFileChanged() const
{
    if (m_filePath.isEmpty())
        return false;
    struct stat st {};
    if (::stat(QFile::encodeName(m_filePath).constData(), &st) != 0)
        return true;
#ifdef __APPLE__
    const qint64 mtimeNs = qint64(st.st_mtimespec.tv_sec) * 1000000000LL + qint64(st.st_mtimespec.tv_nsec);
#else
    const qint64 mtimeNs = qint64(st.st_mtim.tv_sec) * 1000000000LL + qint64(st.st_mtim.tv_nsec);
#endif
    return m_loadedSize != qint64(st.st_size) || m_loadedMtimeNs != mtimeNs ||
           m_loadedInode != quint64(st.st_ino);
}

void ImageDocumentTab::recordLoadedFileStat()
{
    m_loadedSize = -1;
    m_loadedMtimeNs = 0;
    m_loadedInode = 0;
    if (m_filePath.isEmpty())
        return;
    struct stat st {};
    if (::stat(QFile::encodeName(m_filePath).constData(), &st) == 0) {
        m_loadedSize = qint64(st.st_size);
#ifdef __APPLE__
        m_loadedMtimeNs = qint64(st.st_mtimespec.tv_sec) * 1000000000LL + qint64(st.st_mtimespec.tv_nsec);
#else
        m_loadedMtimeNs = qint64(st.st_mtim.tv_sec) * 1000000000LL + qint64(st.st_mtim.tv_nsec);
#endif
        m_loadedInode = quint64(st.st_ino);
    }
}

void ImageDocumentTab::reloadFromDisk()
{
    m_loaded = false;
    m_isSvg = false;
    m_image = QImage();
    delete m_svg;
    m_svg = nullptr;
    m_imageSize = QSize();
    m_formatLabel.clear();
    m_lastError.clear();

    if (m_filePath.isEmpty() || !QFileInfo::exists(m_filePath)) {
        m_lastError = tr("File immagine non trovato.");
        m_errorLabel->setText(m_lastError);
        m_errorBar->show();
        m_openAsTextBtn->hide();
        updateInfoLabels();
        updateCanvasSize();
        return;
    }

    recordLoadedFileStat();
    const QFileInfo fi(m_filePath);
    const QString ext = fi.suffix().toLower();
    if (ext == QLatin1String("svg")) {
        QFile f(m_filePath);
        if (f.open(QIODevice::ReadOnly)) {
            m_svg = new QSvgRenderer(f.readAll(), this);
            if (m_svg->isValid()) {
                m_isSvg = true;
                m_loaded = true;
                m_imageSize = m_svg->defaultSize();
                if (m_imageSize.isEmpty())
                    m_imageSize = QSize(256, 256);
                m_formatLabel = QStringLiteral("SVG");
            } else {
                m_lastError = tr("Impossibile decodificare il file SVG.");
            }
        } else {
            m_lastError = tr("Impossibile leggere il file: %1").arg(f.errorString());
        }
        m_openAsTextBtn->setVisible(m_loaded);
    } else {
        m_openAsTextBtn->hide();
        QImageReader reader(m_filePath);
        reader.setAutoTransform(true);
        const QByteArray fmt = reader.format();
        QImage img = reader.read();
        if (!img.isNull()) {
            m_image = std::move(img);
            m_imageSize = m_image.size();
            m_loaded = true;
            m_formatLabel = fmt.isEmpty() ? ext.toUpper() : QString::fromLatin1(fmt).toUpper();
        } else {
            m_lastError = reader.errorString().isEmpty()
                              ? tr("Impossibile decodificare l'immagine.")
                              : tr("Impossibile decodificare l'immagine: %1").arg(reader.errorString());
        }
    }

    if (m_loaded) {
        m_errorBar->hide();
        if (m_fitToWindow)
            m_zoom = computeFitZoom();
    } else {
        m_errorLabel->setText(m_lastError);
        m_errorOpenTextBtn->setText(ext == QLatin1String("svg") ? tr("Modifica sorgente")
                                                               : tr("Apri comunque come testo (sola lettura)"));
        m_errorBar->show();
    }
    updateCanvasSize();
    updateInfoLabels();
}

double ImageDocumentTab::computeFitZoom() const
{
    if (!m_loaded || m_imageSize.isEmpty() || !m_scroll)
        return 1.0;
    const QSize vp = m_scroll->viewport()->size();
    const int availW = qMax(64, vp.width() - 32);
    const int availH = qMax(64, vp.height() - 32);
    const double zx = double(availW) / double(m_imageSize.width());
    const double zy = double(availH) / double(m_imageSize.height());
    // Non ingrandisce oltre il 100% in modalità Adatta per immagini piccole; scala in giù se più grandi.
    const double fit = m_isSvg ? qMin(zx, zy) : qMin(1.0, qMin(zx, zy));
    return qBound(kMinZoom, fit, kMaxZoom);
}

void ImageDocumentTab::setZoomFactor(double zoom)
{
    const double clamped = qBound(kMinZoom, zoom, kMaxZoom);
    m_fitToWindow = false;
    m_fitBtn->setChecked(false);
    if (qFuzzyCompare(m_zoom, clamped))
        return;
    m_zoom = clamped;
    updateCanvasSize();
    updateInfoLabels();
}

void ImageDocumentTab::zoomStep(int direction)
{
    if (direction == 0) {
        setFitToWindow();
        return;
    }
    setZoomFactor(direction > 0 ? m_zoom * kZoomStepFactor : m_zoom / kZoomStepFactor);
}

void ImageDocumentTab::setFitToWindow()
{
    m_fitToWindow = true;
    m_fitBtn->setChecked(true);
    m_zoom = computeFitZoom();
    updateCanvasSize();
    updateInfoLabels();
}

void ImageDocumentTab::setActualSize()
{
    setZoomFactor(1.0);
}

void ImageDocumentTab::updateCanvasSize()
{
    if (!m_canvas || !m_scroll)
        return;
    const QSize vp = m_scroll->viewport()->size();
    if (!m_loaded || m_imageSize.isEmpty()) {
        m_canvas->resize(qMax(1, vp.width()), qMax(1, vp.height()));
        m_canvas->update();
        return;
    }
    const int w = qMax(1, qRound(m_imageSize.width() * m_zoom)) + 32;
    const int h = qMax(1, qRound(m_imageSize.height() * m_zoom)) + 32;
    m_canvas->resize(qMax(vp.width(), w), qMax(vp.height(), h));
    const bool canPan = (w > vp.width() || h > vp.height());
    m_canvas->setCursor(canPan ? (m_panning ? Qt::ClosedHandCursor : Qt::OpenHandCursor) : Qt::ArrowCursor);
    m_canvas->update();
}

void ImageDocumentTab::updateInfoLabels()
{
    m_zoomLabel->setText(QStringLiteral("%1%").arg(qRound(m_zoom * 100.0)));
    if (!m_loaded) {
        m_infoLabel->clear();
        return;
    }
    QStringList parts;
    parts << QStringLiteral("%1 × %2 px").arg(m_imageSize.width()).arg(m_imageSize.height());
    if (!m_formatLabel.isEmpty())
        parts << m_formatLabel;
    const QString sz = formatFileSize(m_loadedSize);
    if (!sz.isEmpty())
        parts << sz;
    m_infoLabel->setText(parts.join(QStringLiteral(" · ")));
}

bool ImageDocumentTab::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_scroll->viewport() && event->type() == QEvent::Resize) {
        if (m_fitToWindow && m_loaded)
            m_zoom = computeFitZoom();
        updateCanvasSize();
        updateInfoLabels();
    } else if ((watched == m_scroll->viewport() || watched == m_canvas) && event->type() == QEvent::Wheel) {
        auto *we = static_cast<QWheelEvent *>(event);
        if (we->modifiers() & Qt::ControlModifier) {
            const int dy = we->angleDelta().y();
            if (dy != 0)
                setZoomFactor(m_zoom * std::pow(1.0015, dy));
            return true;
        }
    } else if ((watched == m_scroll->viewport() || watched == m_canvas) && event->type() == QEvent::NativeGesture) {
        auto *nge = static_cast<QNativeGestureEvent *>(event);
        if (nge->gestureType() == Qt::ZoomNativeGesture) {
            setZoomFactor(m_zoom * (1.0 + nge->value()));
            return true;
        }
    } else if (watched == m_canvas && event->type() == QEvent::MouseButtonPress) {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton &&
            (m_scroll->horizontalScrollBar()->maximum() > 0 || m_scroll->verticalScrollBar()->maximum() > 0)) {
            m_panning = true;
            m_panStartPos = me->globalPosition().toPoint();
            m_panStartScroll = QPoint(m_scroll->horizontalScrollBar()->value(), m_scroll->verticalScrollBar()->value());
            m_canvas->setCursor(Qt::ClosedHandCursor);
            return true;
        }
    } else if (watched == m_canvas && event->type() == QEvent::MouseMove && m_panning) {
        auto *me = static_cast<QMouseEvent *>(event);
        const QPoint delta = me->globalPosition().toPoint() - m_panStartPos;
        m_scroll->horizontalScrollBar()->setValue(m_panStartScroll.x() - delta.x());
        m_scroll->verticalScrollBar()->setValue(m_panStartScroll.y() - delta.y());
        return true;
    } else if (watched == m_canvas && event->type() == QEvent::MouseButtonRelease && m_panning) {
        m_panning = false;
        updateCanvasSize();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void ImageDocumentTab::keyPressEvent(QKeyEvent *e)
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
            setFitToWindow();
            return;
        }
        if (e->key() == Qt::Key_1) {
            setActualSize();
            return;
        }
    }
    QWidget::keyPressEvent(e);
}

void ImageDocumentTab::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_toolbar->setStyleSheet(
        QStringLiteral("background: %1; border-bottom: 1px solid %2;").arg(p.panelBg.name(), p.border.name()));
    m_infoLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 12px;").arg(p.fgMuted.name()));
    m_zoomLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 12px;").arg(p.fg.name()));
    m_errorBar->setStyleSheet(
        QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3;")
            .arg(p.panelBg.name(), p.errorFg.name(), p.border.name()));
    m_scroll->viewport()->setStyleSheet(QStringLiteral("background: %1;").arg(p.pdfFrameBg.name()));
    if (m_canvas)
        m_canvas->update();
}
