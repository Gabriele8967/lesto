#pragma once

#include "CompletionIndex.h"
#include "FormulaLibrary.h"
#include "LanguageDetector.h"
#include "LatexContext.h"
#include "LanguageProfile.h"

#include <Qsci/qsciscintilla.h>

#include <QListWidget>
#include <QStringList>
#include <QVector>

#include <vector>

class CompletionPopup;
class SpellMarker;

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

    // Stile di indentazione (da .editorconfig, file o profilo), a capo automatico e chiusura automatica.
    void setIndentStyle(const IndentStyle &style);
    IndentStyle indentStyle() const { return m_indentStyle; }
    void setAutoCloseEnabled(bool enabled);
    bool autoCloseEnabled() const { return m_autoCloseEnabled; }

    // A capo automatico per scheda, con preferenza ricordata per linguaggio (Alt+Z).
    static bool defaultWordWrapForLanguage(const QString &langId);
    static bool savedWordWrapForLanguage(const QString &langId);
    static void setSavedWordWrapForLanguage(const QString &langId, bool enabled);
    static void flushSavedWordWrapPreferences();
    void setWordWrapEnabled(bool enabled);
    bool wordWrapEnabled() const { return m_wordWrapEnabled; }

    // Commenta/scommenta la riga o selezione corrente secondo il linguaggio (Ctrl+/).
    void toggleComment();

    // Aggiorna colori di editor, margini, lexer e popup dal tema corrente.
    // Suggerimento discreto mostrato solo quando il foglio è vuoto (nessun costo mentre si scrive).
    void setEmptyHint(const QString &hint);
    void applyTheme();

    bool isMathAt(int pos) const;
    // Cartella rispetto a cui LaTeX risolve i percorsi (vuota per un foglio senza nome).
    void setBaseDir(const QString &dir) { m_baseDir = dir; }
    QString baseDir() const { return m_baseDir; }
    // Aggiunge \usepackage dopo \documentclass, se manca. false se il documento non ha \documentclass.
    bool ensurePackage(const QString &package);
    // Nomi di \begin/\end evidenziati (inizio in byte), {-1,-1} se nessuno.
    QPair<int, int> highlightedEnvironment() const { return m_environmentRange; }
    SpellMarker *spelling();

    quint64 revision() const { return m_rev; }
    QByteArray utf8Text() const;
    void setUtf8Text(const QByteArray &utf8, bool markModified = false);

    // Chiavi bibliografiche e etichette di progetto (caricate dal chiamante in background).
    void setBibKeys(const QStringList &keys) { m_bibKeys = keys; }
    void setProjectLabels(const QStringList &labels) { m_projectLabels = labels; }

    // Fusione completamenti asincroni da LSP (scarta se rev o posizione sono cambiati; non sposta selezione).
    void mergeLspCompletions(quint64 rev, int expectedCursorPos, const QVector<LspCompletionItem> &lspItems);
    void triggerCompletion(); // Ctrl+Spazio
    // Inserisce una formula pronta al cursore, con $ $ o \[ \] se il cursore è nel testo.
    void insertFormula(const CompletionEntry &entry);

    // Indicatori di errore/avviso (riga 1-based). Non sposta cursore né focus.
    void showError(int line, const QString &message);
    void setDiagnostics(const QVector<EditorDiagnostic> &diags);
    void clearErrors();
    // 1-based line, 0-based col. takeFocus=false: solo posizione (es. fine di una lettura asincrona), il fuoco lo decide la finestra.
    void goToLine(int line, int col = 0, bool takeFocus = true);
    int firstVisibleDocLine() const;
    bool isScrolledToBottom() const;
    void scrollToDocLine(int line0);

    // Supporto Trova / Sostituisci (evidenziazione virtualizzata sulla sola viewport + 1 undo su Sostituisci tutto).
    QPair<int, int> visibleByteRange(int marginLines = 40) const;
    void setFindHighlights(const QVector<QPair<int, int>> &ranges, int currentStart = -1, int currentLen = 0);
    void clearFindHighlights();
    bool hasFindHighlights() const { return m_hasFindHighlights; }
    int findHighlightCountForTest() const { return m_visibleFindHighlightCount; }
    void selectByteRange(int start, int length);
    QPair<int, int> selectionByteRange() const;
    void replaceByteRange(int start, int length, const QByteArray &utf8);
    bool replaceByteSpanAtomic(int startByte, int endByte, const QByteArray &utf8);
    int replaceAllByteRanges(const QVector<QPair<int, int>> &ranges, const QVector<QByteArray> &replacements);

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

public slots:
    void paste() override;

signals:
    void revisionChanged(quint64 rev);
    void lspCompletionRequested(quint64 rev, int cursorPos, int line0, int byteCol);
    void ctrlClicked(int line1Based, int byteCol0Based);
    void hoverRequested(int line0, int byteCol, const QPoint &globalPos);
    void viewportChanged();
    void compileRequested();        // Ctrl+Invio in LaTeX
    void notice(const QString &text);
    void packageNeeded(const QString &package);
    void formulaPaletteRequested(); // Ctrl+Spazio in LaTeX, senza nulla da completare

protected:
    bool event(QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void focusOutEvent(QFocusEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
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
    QStringList localDocumentWords(bool forceRefresh = false) const;

    void onModified(int pos, int type, const char *, int length, int, int, int, int, int, int);
    void onUpdateUi(int updated);

    // completamento
    void updatePopup(bool explicitTrigger = false);
    void updateCodePopup(bool explicitTrigger);
    void refreshPopupGeometryAndShow(int prefixBytes);
    void hidePopup();
    void acceptCompletion();
    void insertSnippet(int from, int to, const QString &snippet);
    void insertEntry(int from, int to, const CompletionEntry &entry);
    bool enterAcceptsCompletion() const;
    bool closeEnvironmentOnEnter();
    int unclosedEnvironments(const QString &env) const;

    // scrittura assistita (LatexTyping.cpp)
    struct EnvironmentPair {
        QString name;
        int start = 0;     // byte: inizio del nome
        int partner = -1;  // byte: inizio dello stesso nome all'altro capo
        bool isBegin = false;
    };
    bool isLatexShortcut(int key, Qt::KeyboardModifiers mods) const;
    bool handleLatexKey(QKeyEvent *e);
    bool typeDollar();
    void toggleStyle(bool bold);
    bool continueList();
    bool pasteClipboardImage();
    EnvironmentPair environmentAt(int pos) const;
    void syncEnvironment(const EnvironmentPair &before, int oldLength);
    void highlightEnvironment();
    std::vector<Item> pathItems() const;
    void processKey(QKeyEvent *e);
    void refreshDocumentMacros();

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
    bool m_wordWrapEnabled = true;
    QFont m_monoFont;
    class QLabel *m_emptyHint = nullptr;
    void updateEmptyHint();

    quint64 m_rev = 0;
    QStringList m_bibKeys;
    QStringList m_projectLabels;
    QStringList m_labels;
    DocumentMacros m_docMacros;
    QString m_docPreamble;
    quint64 m_labelsRev = ~0ull;
    QStringList m_docWords;
    quint64 m_docWordsRev = ~0ull;
    double m_docWordsAtMs = -1e9;
    int m_docWordsCenterPos = -1;

    CompletionPopup *m_popup = nullptr;
    LatexContext::Completion m_ctx;
    QString m_codePrefix;
    int m_popupCursorPos = -1;
    std::vector<Item> m_items;

    std::vector<Field> m_fields;
    int m_navIndex = 0;
    bool m_internalEdit = false;

    QVector<EditorDiagnostic> m_diagnostics;
    bool m_hasFindHighlights = false;
    int m_findClearFrom = 0;
    int m_findClearTo = 0;
    int m_visibleFindHighlightCount = 0;

    // misure
    SpellMarker *m_spelling = nullptr;
    QString m_baseDir;
    QPair<int, int> m_environmentRange{-1, -1};
    bool m_renamingEnvironment = false;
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
