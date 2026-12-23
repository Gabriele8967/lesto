#pragma once

#include "PdfView.h"

#include <QLabel>
#include <QToolButton>
#include <QColor>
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
    void setDetached(bool detached);
    void setTabMode(bool asTab);
    void applyTheme();

protected:
    void resizeEvent(QResizeEvent *e) override;

signals:
    void hideRequested();
    void detachToggled(bool detached);
    void tabModeToggled(bool asTab);
    void detailsRequested();
    void refreshSyncRequested();
    void invertPagesToggled(bool on);

private:
    // Mostra solo i controlli che entrano: il testo della barra non deve mai allargare il pannello.
    void fitHeader();

    bool m_syncStaleWanted = false;
    QToolButton *m_tabBtn = nullptr;
    QToolButton *m_detachBtn = nullptr;
    QToolButton *m_hideBtn = nullptr;
    QWidget *m_header = nullptr;
    QToolButton *m_statusChip = nullptr;
    QToolButton *m_syncStaleBtn = nullptr;
    QToolButton *m_invertBtn = nullptr;
    QLabel *m_info = nullptr;
    QWidget *m_zoom = nullptr; // −, +, Adatta
    QColor m_statusColor;
    PdfView *m_pdf = nullptr;
};
