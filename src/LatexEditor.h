#pragma once

#include "CompletionIndex.h"
#include "LanguageDetector.h"
#include "LatexContext.h"
#include "LanguageProfile.h"

#include <Qsci/qsciscintilla.h>

#include <QListWidget>
#include <QStringList>
#include <QVector>

#include <vector>

class CompletionPopup;

struct LspCompletionItem {
    QString label;
    QString insertText; // opzionale; se vuoto usa label
    QString detail;
    int kind = 0;
};

struct EditorDiagnostic {
    int line = 1;       // 1-based
    int colStart = 0;   // byte offset nella riga (0-based)
    int colEnd = 0;     // byte offset nella riga (0 = intera riga)
    bool isWarning = false;
    QString message;
};

// Editor multi-linguaggio basato su QScintilla (codice + LaTeX):
// - cambio linguaggio dinamico con sintassi Chiaro/Scuro per tutti i linguaggi;
// - completamenti locali immediati (LaTeX + parole/keyword del codice);
// - fusione asincrona dei completamenti LSP senza spostare la selezione;
// - modelli LaTeX con campi (Tab/Shift+Tab/Esc) e nome ambiente sincronizzato;
// - diagnostica inline (errori/avvisi) e Ctrl+clic (SyncTeX o vai a definizione);
// - misura della latenza tasto → disegno del fotogramma.
class LatexEditor : public QsciScintilla {
    Q_OBJECT
public:
    explicit LatexEditor(QWidget *parent = nullptr);

    // Profilo linguaggio corrente (default "latex" per compatibilità fase 0).
    void setLanguage(const QString &langId);
    QString languageId() const { return m_langId; }
    bool isLatex() const { return m_isLatex; }

    // Stile di indentazione (da .editorconfig, file o profilo) e chiusura automatica parentesi/virgolette.
    void setIndentStyle(const IndentStyle &style);
    IndentStyle indentStyle() const { return m_indentStyle; }
    void setAutoCloseEnabled(bool enabled);
    bool autoCloseEnabled() const { return m_autoCloseEnabled; }

    // Commenta/scommenta la riga o selezione corrente secondo il linguaggio (Ctrl+/).
    void toggleComment();

    // Aggiorna colori di editor, margini, lexer e popup dal tema corrente.
    void applyTheme();

    quint64 revision() const { return m_rev; }
    QByteArray utf8Text() const;

    // Chiavi bibliografiche e etichette di progetto (caricate dal chiamante in background).
    void setBibKeys(const QStringList &keys) { m_bibKeys = keys; }
    void setProjectLabels(const QStringList &labels) { m_projectLabels = labels; }

    // Fusione completamenti asincroni da LSP (scarta se rev o posizione sono cambiati; non sposta selezione).
    void mergeLspCompletions(quint64 rev, int expectedCursorPos, const QVector<LspCompletionItem> &lspItems);
    void triggerCompletion(); // Ctrl+Spazio

    // Indicatori di errore/avviso (riga 1-based). Non sposta cursore né focus.
    void showError(int line, const QString &message);
    void setDiagnostics(const QVector<EditorDiagnostic> &diags);
    void clearErrors();
    void goToLine(int line, int col = 0); // 1-based line, 0-based col

    // Stato del completamento, per i test.
    bool completionVisible() const;
    QStringList completionItems() const;
    int completionCurrentRow() const;
    bool snippetActive() const { return !m_fields.empty(); }
    int cursorPosition() const;
    void currentLineColUtf8(int &line0, int &byteCol) const;

    // Latenze misurate (ms): tasto → fine del disegno dell'editor.
    const std::vector<double> &keyLatencies() const { return m_keyLatencies; }
    const std::vector<double> &completionLatencies() const { return m_completionLatencies; }
    void resetLatencies();
    void setLatencyTag(const QString &tag) { m_latencyTag = tag; }

signals:
    void revisionChanged(quint64 rev);
    void lspCompletionRequested(quint64 rev, int cursorPos, int line0, int byteCol);
    void ctrlClicked(int line1Based, int byteCol0Based);
    void hoverRequested(int line0, int byteCol, const QPoint &globalPos);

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
        LatexContext::Kind kind = LatexContext::Kind::None;
        const CompletionEntry *entry = nullptr; // per comandi e ambienti LaTeX
        QString value;                          // etichetta, citazione o parola/LSP
        QString insertText;                     // testo da inserire per LSP (se diverso da value)
        QString detail;
        bool isCode = false;
        bool fromLsp = false;
    };

    long sci(unsigned int msg, unsigned long w = 0, long l = 0) const { return SendScintilla(msg, w, l); }
    QString range(int a, int b) const;
    void replaceRange(int a, int b, const QString &text);
    QString lineBeforeCursor() const;
    QString lineIndent() const;
    QString wordPrefixBeforeCursor() const;
    QStringList localDocumentWords() const;

    void onModified(int pos, int type, const char *, int length, int, int, int, int, int, int);
    void onUpdateUi(int updated);

    // completamento
    void updatePopup(bool explicitTrigger = false);
    void updateCodePopup(bool explicitTrigger);
    void refreshPopupGeometryAndShow(int prefixBytes);
    void hidePopup();
    void acceptCompletion();
    void insertSnippet(int from, int to, const QString &snippet);

    // campi del modello
    void endSnippet();
    void selectField(int navIndex);
    std::vector<int> navOrder() const;
    int currentFieldIndex() const;
    bool handleMirroredEdit(QKeyEvent *e);

    QString m_langId = QStringLiteral("latex");
    bool m_isLatex = true;
    IndentStyle m_indentStyle;
    bool m_autoCloseEnabled = true;
    QFont m_monoFont;

    quint64 m_rev = 0;
    QStringList m_bibKeys;
    QStringList m_projectLabels;
    QStringList m_labels;
    quint64 m_labelsRev = ~0ull;
    QStringList m_docWords;
    quint64 m_docWordsRev = ~0ull;

    CompletionPopup *m_popup = nullptr;
    LatexContext::Completion m_ctx;
    QString m_codePrefix;
    int m_popupCursorPos = -1;
    std::vector<Item> m_items;

    std::vector<Field> m_fields;
    int m_navIndex = 0;
    bool m_internalEdit = false;

    QVector<EditorDiagnostic> m_diagnostics;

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
    void applyTheme();

protected:
    void paintEvent(QPaintEvent *e) override;

private:
    LatexEditor *m_editor;
};
