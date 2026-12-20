#include "PdfPreviewPane.h"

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

    m_invertBtn = new QToolButton;
    m_invertBtn->setText(tr("Inverti pagina"));
    m_invertBtn->setCheckable(true);
    connect(m_invertBtn, &QToolButton::toggled, this, &PdfPreviewPane::invertPagesToggled);
    hl->addWidget(m_invertBtn);

    m_info = new QLabel;
    hl->addWidget(m_info);
    pdfLayout->addWidget(m_header);

    m_pdf = new PdfView;
    m_pdf->setMinimumWidth(200);
    pdfLayout->addWidget(m_pdf, 1);
}

void PdfPreviewPane::setStatusChip(const QString &text, const QColor &color)
{
    m_statusChip->setText(text);
    m_statusChip->setStyleSheet(QStringLiteral("QToolButton { font-weight: 600; color: %1; }").arg(color.name()));
}

void PdfPreviewPane::setInfoText(const QString &text) { m_info->setText(text); }
void PdfPreviewPane::setSyncStaleVisible(bool visible) { m_syncStaleBtn->setVisible(visible); }

void PdfPreviewPane::setInvertPagesChecked(bool on)
{
    QSignalBlocker b(m_invertBtn);
    m_invertBtn->setChecked(on);
    m_pdf->setInvertPages(on);
}

void PdfPreviewPane::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_header->setStyleSheet(
        QStringLiteral("background: %1; border-bottom: 1px solid %2;").arg(p.panelBg.name(), p.border.name()));
    m_pdf->applyTheme();
}
