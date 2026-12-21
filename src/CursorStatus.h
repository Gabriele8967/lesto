#pragma once

#include <QLabel>
#include <QPointer>

class LatexEditor;
class DocumentController;
#include "DocumentController.h"

// Barra di stato: riga e colonna del cursore, codifica e fine riga del documento attivo.
// Si aggiorna solo quando il cursore si sposta: nessun lavoro durante il disegno.
class CursorStatus : public QLabel
{
    Q_OBJECT
public:
    explicit CursorStatus(QWidget *parent = nullptr);
    // Segue il documento attivo; da richiamare anche quando ne cambiano codifica o fine riga.
    void track(DocumentController *docs, DocumentId id);
    void refresh();

private:
    void updatePosition(int line, int index);
    QPointer<LatexEditor> m_editor;
    QMetaObject::Connection m_conn;
    DocumentController *m_docs = nullptr;
    DocumentId m_id = 0;
};
