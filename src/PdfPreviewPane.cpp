#include "PdfPreviewPane.h"

#include "Icons.h"
#include "ThemeManager.h"

#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QVBoxLayout>

PdfPreviewPane::PdfPreviewPane(QWidget *parent)
    : QWidget(parent)
{
    auto *pdfLayout = new QVBoxLayout(this);
    pdfLayout->setContentsMargins(0, 0, 0, 0);
    pdfLayout->setSpacing(0);

    m_header = new QWidget;
    m_header->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto *hl = new QHBoxLayout(m_header);
    hl->setContentsMargins(8, 3, 8, 3);

    m_statusChip = new QToolButton;
    m_statusChip->setAutoRaise(true);
    m_statusChip->setToolTip(tr("Clic per i dettagli della compilazione"));
    connect(m_statusChip, &QToolButton::clicked, this, &PdfPreviewPane::detailsRequested);
    hl->addWidget(m_statusChip);

    m_syncStaleBtn = new QToolButton;
    m_syncStaleBtn->setText(tr("Mappa SyncTeX vecchia · Aggiorna"));
    m_syncStaleBtn->hide();
    connect(m_syncStaleBtn, &QToolButton::clicked, this, &PdfPreviewPane::refreshSyncRequested);
    hl->addWidget(m_syncStaleBtn);

    hl->addStretch();

    m_zoom = new QWidget;
    auto *zl = new QHBoxLayout(m_zoom);
    zl->setContentsMargins(0, 0, 0, 0);
    zl->setSpacing(2);
    const auto zoomButton = [this, zl](const QString &text, const QString &tip, int direction) {
        auto *b = new QToolButton;
        b->setText(text);
        b->setToolTip(tip);
        connect(b, &QToolButton::clicked, this, [this, direction] { m_pdf->zoomStep(direction); });
        zl->addWidget(b);
    };
    zoomButton(QStringLiteral("−"), tr("Riduci la pagina (Ctrl e rotella sul PDF)"), -1);
    zoomButton(QStringLiteral("+"), tr("Ingrandisci la pagina (Ctrl e rotella sul PDF)"), 1);
    zoomButton(tr("Adatta"), tr("Pagina larga quanto il pannello"), 0);
    hl->addWidget(m_zoom);

    m_invertBtn = new QToolButton;
    m_invertBtn->setText(tr("Inverti pagina"));
    m_invertBtn->setCheckable(true);
    connect(m_invertBtn, &QToolButton::toggled, this, &PdfPreviewPane::invertPagesToggled);
    hl->addWidget(m_invertBtn);

    m_info = new QLabel;
    hl->addWidget(m_info);

    m_tabBtn = new QToolButton;
    m_tabBtn->setAutoRaise(true);
    m_tabBtn->setCheckable(true);
    m_tabBtn->setToolTip(tr("Apri l'anteprima come scheda a schermo intero"));
    m_tabBtn->setAccessibleName(tr("Anteprima PDF come scheda"));
    Icons::bind(m_tabBtn, Icons::Id::TabView, Icons::Tone::Normal);
    connect(m_tabBtn, &QToolButton::toggled, this, &PdfPreviewPane::tabModeToggled);
    hl->addWidget(m_tabBtn);

    m_detachBtn = new QToolButton;
    m_detachBtn->setAutoRaise(true);
    m_detachBtn->setCheckable(true);
    m_detachBtn->setToolTip(tr("Apri l'anteprima in una finestra separata"));
    m_detachBtn->setAccessibleName(tr("Finestra separata anteprima PDF"));
    Icons::bind(m_detachBtn, Icons::Id::PopOut, Icons::Tone::Normal);
    connect(m_detachBtn, &QToolButton::toggled, this, &PdfPreviewPane::detachToggled);
    hl->addWidget(m_detachBtn);

    m_hideBtn = new QToolButton;
    m_hideBtn->setAutoRaise(true);
    m_hideBtn->setText(QStringLiteral("✕"));
    m_hideBtn->setToolTip(tr("Nascondi l'anteprima (Ctrl+\\ per mostrarla di nuovo)"));
    connect(m_hideBtn, &QToolButton::clicked, this, &PdfPreviewPane::hideRequested);
    hl->addWidget(m_hideBtn);
    m_header->setFixedHeight(m_header->sizeHint().height());
    pdfLayout->addWidget(m_header);

    m_pdf = new PdfView;
    m_pdf->setMinimumWidth(80);
    m_pdf->setTextSelectionEnabled(true);
    pdfLayout->addWidget(m_pdf, 1);
}

void PdfPreviewPane::setStatusChip(const QString &text, const QColor &color)
{
    // Chiamata a ogni tasto: stile e spazi si ricalcolano solo quando cambia davvero qualcosa.
    if (color != m_statusColor) {
        m_statusColor = color;
        m_statusChip->setStyleSheet(QStringLiteral("QToolButton { font-weight: 600; color: %1; }").arg(color.name()));
    }
    if (m_statusChip->text() == text)
        return;
    m_statusChip->setText(text);
    fitHeader();
}

void PdfPreviewPane::setInfoText(const QString &text)
{
    if (m_info->text() == text)
        return;
    m_info->setText(text);
    fitHeader();
}

void PdfPreviewPane::setSyncStaleVisible(bool visible)
{
    if (m_syncStaleWanted == visible)
        return;
    m_syncStaleWanted = visible;
    fitHeader();
}

void PdfPreviewPane::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    fitHeader();
}

void PdfPreviewPane::fitHeader()
{
    const QMargins m = m_header->layout()->contentsMargins();
    const int gap = qMax(0, m_header->layout()->spacing());
    int left = width() - m.left() - m.right() - m_hideBtn->sizeHint().width() -
               (m_detachBtn ? m_detachBtn->sizeHint().width() + gap : 0) -
               (m_tabBtn ? m_tabBtn->sizeHint().width() + gap : 0);
    // In ordine di importanza: chi non entra sparisce, senza chiedere altro spazio al divisore.
    const auto place = [&left, gap](QWidget *w, bool wanted) {
        const int need = w->sizeHint().width() + gap;
        const bool fits = wanted && need <= left;
        if (fits)
            left -= need;
        w->setVisible(fits);
    };
    place(m_statusChip, true);
    place(m_syncStaleBtn, m_syncStaleWanted);
    place(m_zoom, true);
    place(m_info, true);
    place(m_invertBtn, true); // è anche nel menu Visualizza
}

void PdfPreviewPane::setInvertPagesChecked(bool on)
{
    QSignalBlocker b(m_invertBtn);
    m_invertBtn->setChecked(on);
    m_pdf->setInvertPages(on);
}

void PdfPreviewPane::setDetached(bool detached)
{
    if (!m_detachBtn)
        return;
    QSignalBlocker b(m_detachBtn);
    m_detachBtn->setChecked(detached);
    m_detachBtn->setToolTip(detached ? tr("Riaggancia l'anteprima nella finestra principale")
                                     : tr("Apri l'anteprima in una finestra separata"));
}

void PdfPreviewPane::setTabMode(bool asTab)
{
    if (!m_tabBtn)
        return;
    QSignalBlocker b(m_tabBtn);
    m_tabBtn->setChecked(asTab);
    m_tabBtn->setToolTip(asTab ? tr("Riaggancia l'anteprima affiancata al codice")
                               : tr("Apri l'anteprima come scheda a schermo intero"));
}

void PdfPreviewPane::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_header->setStyleSheet(
        QStringLiteral("background: %1; border-bottom: 1px solid %2;").arg(p.panelBg.name(), p.border.name()));
    m_pdf->applyTheme();
}
