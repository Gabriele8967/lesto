#pragma once

#include "PdfView.h"

#include <QLabel>
#include <QToolButton>
#include <QWidget>

// Pannello di anteprima PDF con barra di stato compilazione, avviso SyncTeX
// e pulsante "Inverti pagina" sincronizzato con il menu Visualizza.
class PdfPreviewPane : public QWidget {
    Q_OBJECT
public:
    explicit PdfPreviewPane(QWidget *parent = nullptr);

    PdfView *pdfView() const { return m_pdf; }
    QString statusText() const { return m_statusChip->text(); }

    void setStatusChip(const QString &text, const QColor &color);
    void setInfoText(const QString &text);
    void setSyncStaleVisible(bool visible);
    void setInvertPagesChecked(bool on);
    void applyTheme();

signals:
    void detailsRequested();
    void refreshSyncRequested();
    void invertPagesToggled(bool on);

private:
    QWidget *m_header = nullptr;
    QToolButton *m_statusChip = nullptr;
    QToolButton *m_syncStaleBtn = nullptr;
    QToolButton *m_invertBtn = nullptr;
    QLabel *m_info = nullptr;
    PdfView *m_pdf = nullptr;
};
