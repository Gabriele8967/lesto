#include "PdfDocumentTab.h"
#include "Icons.h"

#include "PdfView.h"
#include "ThemeManager.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>
#include <sys/stat.h>

namespace {

QString humanFileSize(qint64 bytes)
{
    if (bytes < 0)
        return {};
    if (bytes < 1024)
        return QObject::tr("%1 B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QObject::tr("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 1);
    return QObject::tr("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 2);
}

} // namespace

// ------------------------------------------------------------------ PdfDocumentTab

PdfDocumentTab::PdfDocumentTab(const QString &filePath, bool detectedByContent, QWidget *parent)
    : QWidget(parent), m_filePath(filePath), m_detectedByContent(detectedByContent)
{
    setObjectName(QStringLiteral("PdfDocumentTab"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // 1) Barra controlli PDF compatta
    m_toolbar = new QWidget;
    m_toolbar->setObjectName(QStringLiteral("PdfToolbar"));
    auto *tb = new QHBoxLayout(m_toolbar);
    tb->setContentsMargins(8, 4, 8, 4);
    tb->setSpacing(6);

    tb->addWidget(new QLabel(tr("Pagina")));
    m_pageSpin = new QSpinBox;
    m_pageSpin->setRange(1, 1);
    m_pageSpin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    m_pageSpin->setFixedWidth(56);
    m_pageSpin->setAlignment(Qt::AlignCenter);
    m_pageSpin->setToolTip(tr("Salta alla pagina (Ctrl+G)"));
    connect(m_pageSpin, &QSpinBox::editingFinished, this, [this] {
        if (m_pdf && m_pdf->pageCount() > 0) {
            m_pdf->scrollToPage(m_pageSpin->value() - 1, 0.0);
            m_pdf->setFocus();
        }
    });
    tb->addWidget(m_pageSpin);

    m_pageTotalLabel = new QLabel(QStringLiteral("/ —"));
    tb->addWidget(m_pageTotalLabel);

    tb->addSpacing(8);

    m_zoomOutBtn = new QToolButton;
    m_zoomOutBtn->setText(QStringLiteral("−"));
    m_zoomOutBtn->setToolTip(tr("Riduci zoom (Ctrl+-)"));
    connect(m_zoomOutBtn, &QToolButton::clicked, this, [this] { m_pdf->setZoomFactor(m_pdf->zoomFactor() / 1.2); });
    tb->addWidget(m_zoomOutBtn);

    m_zoomLabel = new QLabel(QStringLiteral("100%"));
    m_zoomLabel->setMinimumWidth(44);
    m_zoomLabel->setAlignment(Qt::AlignCenter);
    tb->addWidget(m_zoomLabel);

    m_zoomInBtn = new QToolButton;
    m_zoomInBtn->setText(QStringLiteral("+"));
    m_zoomInBtn->setToolTip(tr("Aumenta zoom (Ctrl++)"));
    connect(m_zoomInBtn, &QToolButton::clicked, this, [this] { m_pdf->setZoomFactor(m_pdf->zoomFactor() * 1.2); });
    tb->addWidget(m_zoomInBtn);

    m_fitWidthBtn = new QToolButton;
    m_fitWidthBtn->setText(tr("Adatta larghezza"));
    m_fitWidthBtn->setCheckable(true);
    m_fitWidthBtn->setChecked(true);
    connect(m_fitWidthBtn, &QToolButton::clicked, this, [this] {
        m_pdf->setFitWidth();
        m_fitWidthBtn->setChecked(true);
        m_fitPageBtn->setChecked(false);
    });
    tb->addWidget(m_fitWidthBtn);

    m_fitPageBtn = new QToolButton;
    m_fitPageBtn->setText(tr("Adatta pagina"));
    m_fitPageBtn->setCheckable(true);
    connect(m_fitPageBtn, &QToolButton::clicked, this, [this] {
        m_pdf->setFitPage();
        m_fitPageBtn->setChecked(true);
        m_fitWidthBtn->setChecked(false);
    });
    tb->addWidget(m_fitPageBtn);

    tb->addStretch(1);

    m_invertBtn = new QToolButton;
    m_invertBtn->setText(tr("Inverti pagina"));
    m_invertBtn->setCheckable(true);
    const bool savedInv = QSettings().value(QStringLiteral("pdf/invertPages"), false).toBool();
    m_invertBtn->setChecked(savedInv);
    connect(m_invertBtn, &QToolButton::toggled, this, [this](bool on) {
        if (m_pdf)
            m_pdf->setInvertPages(on);
    });
    tb->addWidget(m_invertBtn);

    m_searchBtn = new QToolButton;
    m_searchBtn->setText(tr("Cerca"));
    m_searchBtn->setToolTip(tr("Cerca nel PDF (Ctrl+F)"));
    connect(m_searchBtn, &QToolButton::clicked, this, &PdfDocumentTab::openSearchBar);
    tb->addWidget(m_searchBtn);

    root->addWidget(m_toolbar);

    // 2) Barra ricerca PDF (nascosta finché non richiesta con Ctrl+F)
    m_searchBar = new QWidget;
    m_searchBar->setObjectName(QStringLiteral("PdfSearchBar"));
    auto *sb = new QHBoxLayout(m_searchBar);
    sb->setContentsMargins(8, 4, 8, 4);
    sb->setSpacing(4);

    m_searchInput = new QLineEdit;
    m_searchInput->setPlaceholderText(tr("Cerca testo nel PDF…"));
    m_searchInput->setClearButtonEnabled(true);
    Icons::bindClearButton(m_searchInput);
    m_searchInput->installEventFilter(this);
    connect(m_searchInput, &QLineEdit::textChanged, this, [this] { m_searchDebounce.start(); });
    sb->addWidget(m_searchInput, 1);

    m_searchCountLabel = new QLabel;
    m_searchCountLabel->setMinimumWidth(100);
    m_searchCountLabel->setAlignment(Qt::AlignCenter);
    sb->addWidget(m_searchCountLabel);

    m_searchPrevBtn = new QToolButton;
    Icons::bind(m_searchPrevBtn, Icons::Id::ArrowUp);
    m_searchPrevBtn->setToolTip(tr("Precedente (Shift+F3)"));
    connect(m_searchPrevBtn, &QToolButton::clicked, this, &PdfDocumentTab::findPrevious);
    sb->addWidget(m_searchPrevBtn);

    m_searchNextBtn = new QToolButton;
    Icons::bind(m_searchNextBtn, Icons::Id::ArrowDown);
    m_searchNextBtn->setToolTip(tr("Successivo (F3)"));
    connect(m_searchNextBtn, &QToolButton::clicked, this, &PdfDocumentTab::findNext);
    sb->addWidget(m_searchNextBtn);

    m_searchCloseBtn = new QToolButton;
    Icons::bind(m_searchCloseBtn, Icons::Id::Close);
    m_searchCloseBtn->setToolTip(tr("Chiudi ricerca (Esc)"));
    connect(m_searchCloseBtn, &QToolButton::clicked, this, &PdfDocumentTab::closeSearchBar);
    sb->addWidget(m_searchCloseBtn);

    m_searchBar->hide();
    root->addWidget(m_searchBar);

    // 3) Barra password inline (mostrata solo se il PDF è protetto da password)
    m_passwordBar = new QWidget;
    m_passwordBar->setObjectName(QStringLiteral("PdfPasswordBar"));
    auto *pb = new QHBoxLayout(m_passwordBar);
    pb->setContentsMargins(10, 6, 10, 6);
    pb->setSpacing(6);

    m_passwordLabel = new QLabel(tr("PDF protetto da password:"));
    pb->addWidget(m_passwordLabel);

    m_passwordInput = new QLineEdit;
    m_passwordInput->setEchoMode(QLineEdit::Password);
    m_passwordInput->setPlaceholderText(tr("Inserisci la password…"));
    connect(m_passwordInput, &QLineEdit::returnPressed, this, &PdfDocumentTab::onPasswordSubmit);
    pb->addWidget(m_passwordInput, 1);

    m_passwordBtn = new QPushButton(tr("Sblocca"));
    connect(m_passwordBtn, &QPushButton::clicked, this, &PdfDocumentTab::onPasswordSubmit);
    pb->addWidget(m_passwordBtn);

    m_passwordBar->hide();
    root->addWidget(m_passwordBar);

    // 3b) Banner errore persistente (reload fallito sopra vecchia revisione o PDF rilevato per contenuto non valido)
    m_errorBar = new QWidget;
    m_errorBar->setObjectName(QStringLiteral("PdfErrorBar"));
    auto *eb = new QHBoxLayout(m_errorBar);
    eb->setContentsMargins(10, 6, 10, 6);
    eb->setSpacing(8);
    m_errorLabel = new QLabel;
    m_errorLabel->setWordWrap(true);
    eb->addWidget(m_errorLabel, 1);
    m_openAsTextBtn = new QPushButton(tr("Apri come testo (sola lettura)"));
    m_openAsTextBtn->hide();
    connect(m_openAsTextBtn, &QPushButton::clicked, this, &PdfDocumentTab::openAsReadOnlyTextRequested);
    eb->addWidget(m_openAsTextBtn);
    m_errorBar->hide();
    root->addWidget(m_errorBar);

    // 4) Vista PDF (riusa PdfView!)
    m_pdf = new PdfView;
    m_pdf->setTextSelectionEnabled(true);
    m_pdf->setInvertPages(savedInv);
    m_pdf->setPlaceholder(tr("Caricamento PDF…"));
    m_pdf->installEventFilter(this);
    root->addWidget(m_pdf, 1);

    connect(m_pdf, &PdfView::currentPageChanged, this, [this](int page0, int total) {
        updatePageControls(page0, total);
        emit viewStateChanged();
    });
    connect(m_pdf, &PdfView::zoomChanged, this, [this](double z) {
        updateZoomLabel(z);
        m_fitWidthBtn->setChecked(m_pdf->fitWidth());
        m_fitPageBtn->setChecked(m_pdf->fitPage());
        emit viewStateChanged();
    });
    connect(m_pdf, &PdfView::searchResultsChanged, this, &PdfDocumentTab::updateSearchCount);
    connect(m_pdf, &PdfView::passwordRequired, this, [this](quint64 rev) {
        m_passwordLabel->setText(m_password.isEmpty() ? tr("Questo PDF è protetto da password:")
                                                      : tr("Password errata. Riprova:"));
        m_passwordBar->show();
        m_passwordInput->setFocus();
        m_passwordInput->selectAll();
        emit loadErrorOccurred(rev, m_passwordLabel->text(), true);
    });
    connect(m_pdf, &PdfView::loadFailed, this, [this](quint64 rev, const QString &err) {
        m_lastError = err;
        m_pdf->setPlaceholder(err);
        if (!m_passwordBar->isVisible()) {
            const QString fname = QFileInfo(m_filePath).fileName();
            m_errorLabel->setText(
                m_pdf->hasDocument()
                    ? tr("Impossibile aggiornare «%1»: %2 (mostrata la versione precedente).").arg(fname, err)
                    : tr("Impossibile aprire «%1» come PDF: %2").arg(fname, err));
            m_openAsTextBtn->setVisible(m_detectedByContent && !m_pdf->hasDocument());
            m_errorBar->show();
        }
        emit loadErrorOccurred(rev, err, m_passwordBar->isVisible());
    });
    connect(m_pdf, &PdfView::revisionShown, this, [this](quint64, double, double) {
        m_lastError.clear();
        m_passwordBar->hide();
        m_errorBar->hide();
        m_openAsTextBtn->hide();
        updatePageControls(m_pdf->currentPage(), m_pdf->pageCount());
        updateZoomLabel(m_pdf->zoomFactor());
    });

    m_reloadDebounce.setSingleShot(true);
    m_reloadDebounce.setInterval(200);
    connect(&m_reloadDebounce, &QTimer::timeout, this, &PdfDocumentTab::reloadFromDisk);

    m_searchDebounce.setSingleShot(true);
    m_searchDebounce.setInterval(120);
    connect(&m_searchDebounce, &QTimer::timeout, this, [this] {
        if (m_pdf && m_searchBar->isVisible())
            m_pdf->searchText(m_searchInput->text());
    });

    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &) {
        watchPath();
        if (hasDiskFileChanged())
            m_reloadDebounce.start();
    });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &) {
        if (QFileInfo::exists(m_filePath)) {
            watchPath();
            // Ricarica SOLO se il PDF stesso è cambiato (mai per file vicini nella stessa cartella!)
            if (hasDiskFileChanged())
                m_reloadDebounce.start();
        }
    });

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &PdfDocumentTab::applyTheme);
    applyTheme();
    watchPath();
    reloadFromDisk();
}

void PdfDocumentTab::watchPath()
{
    if (!m_watcher.files().isEmpty())
        m_watcher.removePaths(m_watcher.files());
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    if (m_filePath.isEmpty())
        return;
    const QFileInfo fi(m_filePath);
    if (fi.exists())
        m_watcher.addPath(m_filePath);
    if (fi.absoluteDir().exists())
        m_watcher.addPath(fi.absolutePath());
}

void PdfDocumentTab::setFilePath(const QString &newPath)
{
    if (m_filePath == newPath)
        return;
    m_filePath = newPath;
    watchPath();
    reloadFromDisk();
}

void PdfDocumentTab::setInitialView(int page0, double zoom, bool fitWidth)
{
    if (m_pdf)
        m_pdf->setInitialView(page0, zoom, fitWidth);
}

int PdfDocumentTab::currentPage() const
{
    return m_pdf ? m_pdf->currentPage() : 0;
}

int PdfDocumentTab::pageCount() const
{
    return m_pdf ? m_pdf->pageCount() : 0;
}

double PdfDocumentTab::zoomFactor() const
{
    return m_pdf ? m_pdf->zoomFactor() : 1.0;
}

bool PdfDocumentTab::fitWidth() const
{
    return m_pdf ? m_pdf->fitWidth() : true;
}

bool PdfDocumentTab::hasDiskFileChanged() const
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

void PdfDocumentTab::recordLoadedFileStat()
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

void PdfDocumentTab::reloadFromDisk()
{
    if (m_filePath.isEmpty() || !m_pdf)
        return;
    recordLoadedFileStat();
    m_pdf->showRevision(m_filePath, ++m_rev, 0.0, 0, m_password);
}

void PdfDocumentTab::submitPassword(const QString &password)
{
    m_password = password;
    reloadFromDisk();
}

void PdfDocumentTab::onPasswordSubmit()
{
    submitPassword(m_passwordInput->text());
}

bool PdfDocumentTab::isPasswordPromptVisible() const
{
    return m_passwordBar && m_passwordBar->isVisible();
}

void PdfDocumentTab::openSearchBar()
{
    m_searchBar->show();
    m_searchInput->setFocus();
    m_searchInput->selectAll();
    if (!m_searchInput->text().isEmpty())
        m_pdf->searchText(m_searchInput->text());
}

void PdfDocumentTab::closeSearchBar()
{
    m_searchDebounce.stop();
    m_searchBar->hide();
    if (m_pdf) {
        m_pdf->clearSearch();
        m_pdf->setFocus();
    }
}

void PdfDocumentTab::findNext()
{
    if (!m_searchBar->isVisible()) {
        openSearchBar();
        return;
    }
    if (m_pdf)
        m_pdf->nextSearchMatch();
}

void PdfDocumentTab::findPrevious()
{
    if (!m_searchBar->isVisible()) {
        openSearchBar();
        return;
    }
    if (m_pdf)
        m_pdf->prevSearchMatch();
}

void PdfDocumentTab::focusPageJump()
{
    m_pageSpin->setFocus();
    m_pageSpin->selectAll();
}

void PdfDocumentTab::setInvertPages(bool on)
{
    QSignalBlocker b(m_invertBtn);
    m_invertBtn->setChecked(on);
    if (m_pdf)
        m_pdf->setInvertPages(on);
}

void PdfDocumentTab::updatePageControls(int page0, int totalPages)
{
    QSignalBlocker b(m_pageSpin);
    const int safeTotal = qMax(1, totalPages);
    m_pageSpin->setRange(1, safeTotal);
    m_pageSpin->setValue(qBound(1, page0 + 1, safeTotal));
    m_pageTotalLabel->setText(totalPages > 0 ? QStringLiteral("/ %1").arg(totalPages) : QStringLiteral("/ —"));
}

void PdfDocumentTab::updateZoomLabel(double zoom)
{
    m_zoomLabel->setText(QStringLiteral("%1%").arg(int(std::lround(zoom * 100.0))));
}

void PdfDocumentTab::updateSearchCount(int currentIdx, int total)
{
    const ThemePalette &p = ThemeManager::instance().palette();
    const bool hasQuery = !m_searchInput->text().isEmpty();
    bool isErr = false;
    if (!hasQuery) {
        m_searchCountLabel->clear();
    } else if (total <= 0) {
        m_searchCountLabel->setText(tr("Nessun risultato"));
        isErr = true;
    } else {
        m_searchCountLabel->setText(tr("%1 di %2").arg(currentIdx + 1).arg(total));
    }
    m_searchCountLabel->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 12px; }")
                                          .arg(isErr ? p.errorFg.name() : p.fgMuted.name()));
    m_searchPrevBtn->setEnabled(total > 0);
    m_searchNextBtn->setEnabled(total > 0);
}

void PdfDocumentTab::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    setStyleSheet(QStringLiteral(
                      "QWidget#PdfToolbar, QWidget#PdfSearchBar { background: %1; border-bottom: 1px solid %2; }"
                      "QWidget#PdfPasswordBar { background: %9; border-bottom: 1px solid %10; }"
                      "QWidget#PdfPasswordBar QLabel { color: %11; font-weight: 600; }"
                      "QWidget#PdfErrorBar { background: %12; border-bottom: 1px solid %13; }"
                      "QWidget#PdfErrorBar QLabel { color: %14; font-weight: 600; }"
                      "QWidget#PdfDocumentTab QLabel { color: %3; }"
                      "QWidget#PdfDocumentTab QLineEdit, QWidget#PdfDocumentTab QSpinBox { background: %4; color: %3;"
                      "  border: 1px solid %2; border-radius: 3px; padding: 2px 6px; }"
                      "QWidget#PdfDocumentTab QToolButton { color: %3; background: transparent; border: 1px solid transparent;"
                      "  border-radius: 3px; padding: 2px 6px; }"
                      "QWidget#PdfDocumentTab QToolButton:hover { background: %5; }"
                      "QWidget#PdfDocumentTab QToolButton:checked { background: %6; color: %7; border: 1px solid %6; }"
                      "QWidget#PdfDocumentTab QPushButton { background: %6; color: %7; border: none;"
                      "  border-radius: 3px; padding: 4px 12px; }"
                      "QWidget#PdfDocumentTab QPushButton:hover { background: %8; }")
                      .arg(p.panelBg.name(), p.border.name(), p.fg.name(), p.surfaceBg.name(), p.hoverBg.name(),
                           p.accentBg.name(), p.accentFg.name(), p.accentHover.name(), p.infoBannerBg.name(),
                           p.infoBannerBorder.name(), p.infoBannerFg.name(), p.diffDelBg.name(),
                           p.errorFg.name(), p.diffDelFg.name()));
    if (m_pdf)
        m_pdf->applyTheme();
}

bool PdfDocumentTab::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape && m_searchBar->isVisible()) {
            closeSearchBar();
            return true;
        }
        if (watched == m_searchInput && (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)) {
            if (ke->modifiers() & Qt::ShiftModifier)
                findPrevious();
            else
                findNext();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ------------------------------------------------------------------ BinaryFilePlaceholder

BinaryFilePlaceholder::BinaryFilePlaceholder(const QString &filePath, qint64 fileSizeBytes, QWidget *parent)
    : QWidget(parent), m_filePath(filePath), m_fileSize(fileSizeBytes)
{
    setObjectName(QStringLiteral("BinaryFilePlaceholder"));
    auto *outer = new QVBoxLayout(this);
    outer->setAlignment(Qt::AlignCenter);
    outer->setSpacing(10);

    m_titleLabel = new QLabel(tr("File binario non visualizzabile come testo"));
    m_titleLabel->setAlignment(Qt::AlignCenter);
    outer->addWidget(m_titleLabel);

    m_detailLabel = new QLabel(tr("%1 (%2)\nIl contenuto non è testo UTF-8 leggibile.")
                                   .arg(QFileInfo(filePath).fileName(), humanFileSize(fileSizeBytes)));
    m_detailLabel->setAlignment(Qt::AlignCenter);
    outer->addWidget(m_detailLabel);

    m_openBtn = new QPushButton(tr("Apri comunque come testo (sola lettura)"));
    m_openBtn->setCursor(Qt::PointingHandCursor);
    connect(m_openBtn, &QPushButton::clicked, this, &BinaryFilePlaceholder::openAsReadOnlyTextRequested);
    outer->addWidget(m_openBtn, 0, Qt::AlignCenter);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &BinaryFilePlaceholder::applyTheme);
    applyTheme();
}

void BinaryFilePlaceholder::setFilePath(const QString &newPath)
{
    m_filePath = newPath;
    m_detailLabel->setText(tr("%1 (%2)\nIl contenuto non è testo UTF-8 leggibile.")
                               .arg(QFileInfo(newPath).fileName(), humanFileSize(m_fileSize)));
}

void BinaryFilePlaceholder::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    setStyleSheet(QStringLiteral(
                      "QWidget#BinaryFilePlaceholder { background: %1; }"
                      "QWidget#BinaryFilePlaceholder QPushButton { background: %2; color: %3; border: 1px solid %4;"
                      "  border-radius: 4px; padding: 6px 14px; }"
                      "QWidget#BinaryFilePlaceholder QPushButton:hover { background: %5; }")
                      .arg(p.bg.name(), p.surfaceBg.name(), p.fg.name(), p.border.name(), p.hoverBg.name()));
    m_titleLabel->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 16px; font-weight: 600; }").arg(p.fg.name()));
    m_detailLabel->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 13px; }").arg(p.fgMuted.name()));
}
