#pragma once

#include <QFileSystemWatcher>
#include <QString>
#include <QTimer>
#include <QWidget>

class PdfView;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QToolButton;

// Scheda standalone per visualizzare file PDF (riconosciuti anche da magic "%PDF-"):
// riusa PdfView con toolbar pagina/zoom/adatta/inverti, ricerca asincrona (Ctrl+F),
// selezione/copia testo (Qt PDF 6.4), sblocco password, ricarica su modifica disco
// e salvataggio posizione/zoom in sessione.
class PdfDocumentTab : public QWidget {
    Q_OBJECT
public:
    explicit PdfDocumentTab(const QString &filePath, bool detectedByContent = false, QWidget *parent = nullptr);

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString &newPath);
    PdfView *pdfView() const { return m_pdf; }

    void setInitialView(int page0, double zoom, bool fitWidth);
    int currentPage() const;
    int pageCount() const;
    double zoomFactor() const;
    bool fitWidth() const;

    void openSearchBar();
    void closeSearchBar();
    void findNext();
    void findPrevious();
    void focusPageJump();
    void setInvertPages(bool on);
    void submitPassword(const QString &password);
    void reloadFromDisk();
    void applyTheme();

    // Accessori per test automatici
    QWidget *searchBarWidget() const { return m_searchBar; }
    QLineEdit *searchInput() const { return m_searchInput; }
    QLabel *searchCountLabel() const { return m_searchCountLabel; }
    QWidget *passwordBarWidget() const { return m_passwordBar; }
    QLineEdit *passwordInput() const { return m_passwordInput; }
    QSpinBox *pageSpin() const { return m_pageSpin; }
    QString lastError() const { return m_lastError; }
    bool isPasswordPromptVisible() const;
    QWidget *errorBannerWidget() const { return m_errorBar; }
    QPushButton *openAsTextFallbackButton() const { return m_openAsTextBtn; }

signals:
    void viewStateChanged();
    void openAsReadOnlyTextRequested();
    void loadErrorOccurred(quint64 rev, const QString &error, bool passwordRequired);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void watchPath();
    bool hasDiskFileChanged() const;
    void recordLoadedFileStat();
    void updatePageControls(int page0, int totalPages);
    void updateZoomLabel(double zoom);
    void updateSearchCount(int currentIdx, int total);
    void onPasswordSubmit();

    QString m_filePath;
    bool m_detectedByContent = false;
    QString m_password;
    QString m_lastError;
    quint64 m_rev = 0;
    qint64 m_loadedSize = -1;
    qint64 m_loadedMtimeNs = 0;
    quint64 m_loadedInode = 0;

    QWidget *m_toolbar = nullptr;
    QSpinBox *m_pageSpin = nullptr;
    QLabel *m_pageTotalLabel = nullptr;
    QToolButton *m_zoomOutBtn = nullptr;
    QLabel *m_zoomLabel = nullptr;
    QToolButton *m_zoomInBtn = nullptr;
    QToolButton *m_fitWidthBtn = nullptr;
    QToolButton *m_fitPageBtn = nullptr;
    QToolButton *m_invertBtn = nullptr;
    QToolButton *m_searchBtn = nullptr;

    QWidget *m_searchBar = nullptr;
    QLineEdit *m_searchInput = nullptr;
    QLabel *m_searchCountLabel = nullptr;
    QToolButton *m_searchPrevBtn = nullptr;
    QToolButton *m_searchNextBtn = nullptr;
    QToolButton *m_searchCloseBtn = nullptr;

    QWidget *m_passwordBar = nullptr;
    QLabel *m_passwordLabel = nullptr;
    QLineEdit *m_passwordInput = nullptr;
    QPushButton *m_passwordBtn = nullptr;

    QWidget *m_errorBar = nullptr;
    QLabel *m_errorLabel = nullptr;
    QPushButton *m_openAsTextBtn = nullptr;

    PdfView *m_pdf = nullptr;
    QFileSystemWatcher m_watcher;
    QTimer m_reloadDebounce;
    QTimer m_searchDebounce;
};

// Segnaposto sicuro per file binari non-PDF: evita di mostrare byte illeggibili nell'editor
// e offre l'apertura esplicita in sola lettura come testo.
class BinaryFilePlaceholder : public QWidget {
    Q_OBJECT
public:
    explicit BinaryFilePlaceholder(const QString &filePath, qint64 fileSizeBytes, QWidget *parent = nullptr);

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString &newPath);
    QPushButton *openAsTextButton() const { return m_openBtn; }
    void applyTheme();

signals:
    void openAsReadOnlyTextRequested();

private:
    QString m_filePath;
    qint64 m_fileSize = 0;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_detailLabel = nullptr;
    QPushButton *m_openBtn = nullptr;
};
