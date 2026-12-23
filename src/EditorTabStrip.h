#pragma once

#include "DocumentController.h"

#include <QTabWidget>
#include <QVector>

// Barra delle schede editor collegata direttamente a DocumentController:
// mantiene la corrispondenza DocumentId <-> indice visivo, aggiorna titoli/stati
// (modificato, caricamento, non leggibile, anteprima) e individua schede riutilizzabili.
class EditorTabStrip : public QTabWidget {
    Q_OBJECT
public:
    explicit EditorTabStrip(DocumentController *docs, QWidget *parent = nullptr);

    DocumentId docIdAt(int index) const;
    DocumentId activeDocId() const;
    int visualIndexOfDoc(DocumentId id) const;
    QVector<DocumentId> visualDocIds() const;

    int addDocumentTab(DocumentId id, bool activate);
    void replaceDocumentWidget(DocumentId id, QWidget *oldWidget, QWidget *newWidget);
    void removeDocumentTab(DocumentId id);
    void updateDocumentTitle(DocumentId id);

    // Trova una scheda riutilizzabile (anteprima pulita o singolo foglio vuoto iniziale).
    DocumentId findReusableDocForOpen(bool preview) const;
    DocumentId findReusableEmptyDocForRecovery() const;

signals:
    void tabOrderChanged();
    void previewPromoteRequested(int index);
    void newTabRequested();

protected:
    void mouseDoubleClickEvent(QMouseEvent *e) override;

private:
    DocumentController *m_docs = nullptr;
};
