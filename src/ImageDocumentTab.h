#pragma once

#include <QFileSystemWatcher>
#include <QImage>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QWidget>

class QLabel;
class QPushButton;
class QScrollArea;
class QSvgRenderer;
class QToolButton;

// Scheda standalone per visualizzare immagini (PNG, JPG, WebP, GIF, BMP, TIFF, SVG, ecc.):
// supporta zoom (+/−/Adatta/100%, Ctrl+rotella, pinch trackpad), trascinamento (pan),
// scacchiera per la trasparenza, informazioni dimensioni/formato, tema chiaro/scuro
// e ricarica automatica quando il file viene rigenerato su disco.
class ImageDocumentTab : public QWidget {
    Q_OBJECT
public:
    explicit ImageDocumentTab(const QString &filePath, QWidget *parent = nullptr);

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString &newPath);

    bool hasImage() const { return m_loaded; }
    QSize imagePixelSize() const { return m_imageSize; }
    double zoomFactor() const { return m_zoom; }
    bool fitToWindow() const { return m_fitToWindow; }
    QString lastError() const { return m_lastError; }

    void setZoomFactor(double zoom);
    void zoomStep(int direction); // -1 riduci, +1 ingrandisci, 0 adatta
    void setFitToWindow();
    void setActualSize();
    void reloadFromDisk();
    void applyTheme();

signals:
    void openAsReadOnlyTextRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *e) override;

private:
    class Canvas;

    void watchPath();
    bool hasDiskFileChanged() const;
    void recordLoadedFileStat();
    void updateCanvasSize();
    void updateInfoLabels();
    double computeFitZoom() const;

    QString m_filePath;
    QString m_formatLabel;
    QString m_lastError;
    qint64 m_loadedSize = -1;
    qint64 m_loadedMtimeNs = 0;
    quint64 m_loadedInode = 0;

    bool m_loaded = false;
    bool m_isSvg = false;
    bool m_fitToWindow = true;
    double m_zoom = 1.0;
    QSize m_imageSize;
    QImage m_image;
    QSvgRenderer *m_svg = nullptr; // figlio della scheda, analizzato una sola volta per caricamento

    QWidget *m_toolbar = nullptr;
    QToolButton *m_zoomOutBtn = nullptr;
    QLabel *m_zoomLabel = nullptr;
    QToolButton *m_zoomInBtn = nullptr;
    QToolButton *m_fitBtn = nullptr;
    QToolButton *m_actualSizeBtn = nullptr;
    QLabel *m_infoLabel = nullptr;
    QToolButton *m_openAsTextBtn = nullptr;

    QWidget *m_errorBar = nullptr;
    QLabel *m_errorLabel = nullptr;
    QPushButton *m_errorOpenTextBtn = nullptr;

    QScrollArea *m_scroll = nullptr;
    Canvas *m_canvas = nullptr;

    bool m_panning = false;
    QPoint m_panStartPos;
    QPoint m_panStartScroll;

    QFileSystemWatcher m_watcher;
    QTimer m_reloadDebounce;
};
