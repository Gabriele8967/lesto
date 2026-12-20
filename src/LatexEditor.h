#pragma once

#include "CompletionIndex.h"
#include "LatexContext.h"

#include <Qsci/qsciscintilla.h>

#include <QListWidget>
#include <QStringList>

#include <vector>

class CompletionPopup;

// Editor LaTeX basato su QScintilla.
// - suggerimenti locali immediati (indice in memoria, etichette, chiavi .bib);
// - modelli con campi: Tab avanza, Shift+Tab torna indietro, Esc chiude;
// - nome dell'ambiente sincronizzato tra \begin{...} e \end{...};
// - ogni inserimento si annulla con una sola operazione;
// - misura della latenza tasto → disegno del fotogramma.
class LatexEditor : public QsciScintilla {
    Q_OBJECT
public:
    explicit LatexEditor(QWidget *parent = nullptr);

    quint64 revision() const { return m_rev; }
    QByteArray utf8Text() const;

    // Chiavi bibliografiche note (caricate dal chiamante in background).
    void setBibKeys(const QStringList &keys) { m_bibKeys = keys; }

    // Indicatori di errore (riga 1-based). Non sposta il cursore né il focus.
    void showError(int line, const QString &message);
    void clearErrors();
    void goToLine(int line); // 1-based, porta il focus all'editor (azione esplicita)

    // Stato del completamento, per i test.
    bool completionVisible() const;
    QStringList completionItems() const;
    bool snippetActive() const { return !m_fields.empty(); }
    int cursorPosition() const;

    // Latenze misurate (ms): tasto → fine del disegno dell'editor.
    const std::vector<double> &keyLatencies() const { return m_keyLatencies; }
    const std::vector<double> &completionLatencies() const { return m_completionLatencies; }
    void resetLatencies();
    void setLatencyTag(const QString &tag) { m_latencyTag = tag; }

signals:
    void revisionChanged(quint64 rev);

protected:
    void keyPressEvent(QKeyEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
    void focusOutEvent(QFocusEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    bool focusNextPrevChild(bool next) override;

private:
    friend class CompletionPopup;
    struct Field {
        int number = 0; // 1..9, 0 = uscita, -1 = intero modello
        int start = 0;  // byte
        int end = 0;    // byte
    };
    struct Item {
        LatexContext::Kind kind;
        const CompletionEntry *entry = nullptr; // per comandi e ambienti
        QString value;                          // per etichette e chiavi
    };

    long sci(unsigned int msg, unsigned long w = 0, long l = 0) const { return SendScintilla(msg, w, l); }
    QString range(int a, int b) const;
    void replaceRange(int a, int b, const QString &text);
    QString lineBeforeCursor() const;
    QString lineIndent() const;

    void onModified(int pos, int type, const char *, int length, int, int, int, int, int, int);
    void onUpdateUi(int updated);

    // completamento
    void updatePopup();
    void hidePopup();
    void acceptCompletion();
    void insertSnippet(int from, int to, const QString &snippet);

    // campi del modello
    void endSnippet();
    void selectField(int navIndex);
    std::vector<int> navOrder() const;
    int currentFieldIndex() const; // indice in m_fields del campo primario che contiene il cursore, o -1
    bool handleMirroredEdit(QKeyEvent *e);

    quint64 m_rev = 0;
    QStringList m_bibKeys;
    QStringList m_labels;
    quint64 m_labelsRev = ~0ull;

    CompletionPopup *m_popup = nullptr;
    LatexContext::Completion m_ctx;
    std::vector<Item> m_items;

    std::vector<Field> m_fields;
    int m_navIndex = 0;
    bool m_internalEdit = false;

    // misure
    double m_keyTime = -1;
    double m_completionKeyTime = -1;
    std::vector<double> m_keyLatencies;
    std::vector<double> m_completionLatencies;
    QString m_latencyTag;
};

class CompletionPopup : public QListWidget {
    Q_OBJECT
public:
    explicit CompletionPopup(LatexEditor *editor);

protected:
    void paintEvent(QPaintEvent *e) override;

private:
    LatexEditor *m_editor;
};
