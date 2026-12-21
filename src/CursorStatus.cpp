#include "CursorStatus.h"

#include "DocumentController.h"
#include "LatexEditor.h"

CursorStatus::CursorStatus(QWidget *parent) : QLabel(parent)
{
    setContentsMargins(8, 0, 8, 0);
    setToolTip(tr("Riga e colonna del cursore, codifica e fine riga"));
}

void CursorStatus::track(DocumentController *docs, DocumentId id)
{
    QObject::disconnect(m_conn);
    m_docs = docs;
    m_id = id;
    const DocumentRecord *doc = docs ? docs->record(id) : nullptr;
    m_editor = (doc && doc->kind == DocumentKind::Text) ? doc->editor : nullptr;
    if (!m_editor) {
        hide();
        return;
    }
    m_conn = connect(m_editor, &QsciScintilla::cursorPositionChanged, this, &CursorStatus::updatePosition);
    int line = 0, index = 0;
    m_editor->getCursorPosition(&line, &index);
    updatePosition(line, index);
    show();
}

void CursorStatus::refresh()
{
    if (!m_editor)
        return;
    int line = 0, index = 0;
    m_editor->getCursorPosition(&line, &index);
    updatePosition(line, index);
}

void CursorStatus::updatePosition(int line, int index)
{
    const DocumentRecord *doc = m_docs ? m_docs->record(m_id) : nullptr;
    QString text = tr("Rg %1, Col %2").arg(line + 1).arg(index + 1);
    if (doc)
        text += QStringLiteral("  ·  ") + DocumentController::encodingLabel(doc->encoding, doc->hasBom) +
                QStringLiteral("  ·  ") + DocumentController::eolLabel(doc->eol);
    setText(text);
}
