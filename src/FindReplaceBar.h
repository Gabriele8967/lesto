#pragma once

#include <QByteArray>
#include <QDialog>
#include <QFutureWatcher>
#include <QPair>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <functional>
#include <memory>

class LatexEditor;
class PdfDocumentTab;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QToolButton;

struct EditorSearchOptions {
    bool caseSensitive = false;
    bool wholeWord = false;
    bool regex = false;

    bool operator==(const EditorSearchOptions &o) const
    {
        return caseSensitive == o.caseSensitive && wholeWord == o.wholeWord && regex == o.regex;
    }
    bool operator!=(const EditorSearchOptions &o) const { return !(*this == o); }
};

struct EditorSearchMatch {
    int start = 0;  // byte offset UTF-8
    int length = 0; // lunghezza in byte UTF-8
};

struct EditorSearchResult {
    QVector<EditorSearchMatch> matches;
    int totalCount = 0;
    bool capped = false;
    bool invalidRegex = false;
    bool complexityLimitHit = false;
    QString errorMessage;
};

struct EditorReplaceAllPlan {
    int replacedCount = 0;
    int spanStart = 0;
    int spanEnd = 0;
    QByteArray spanBytes;
    bool invalidRegex = false;
    bool complexityLimitHit = false;
    bool cancelled = false;
    QString errorMessage;
};

// Motore di ricerca puro (thread-safe, opera direttamente su buffer UTF-8):
// - ricerche letterali veloci (memmem / Boyer-Moore-Horspool ASCII case-insensitive / PCRE2 Unicode);
// - espressioni regolari con limiti rigorosi anti-backtracking (PCRE2 match_limit/depth_limit + budget tempo);
// - callback immediata al primo risultato dalla posizione del cursore;
// - buildReplaceAll off-GUI senza limite a 200.000 occorrenze, cancellabile e con avanzamento.
class EditorSearchEngine {
public:
    static constexpr int kMaxStoredMatches = 200000;
    static constexpr qint64 kRegexTimeBudgetMs = 200;
    static constexpr qint64 kReplaceAllRegexTimeBudgetMs = 2000;

    static EditorSearchResult search(const QByteArray &textUtf8,
                                     const QByteArray &queryUtf8,
                                     const EditorSearchOptions &opts,
                                     int cursorBytePos,
                                     const std::shared_ptr<std::atomic<bool>> &cancelFlag,
                                     const std::function<void(EditorSearchMatch)> &onFirstMatch = {});

    static EditorReplaceAllPlan buildReplaceAll(const QByteArray &textUtf8,
                                                const QByteArray &queryUtf8,
                                                const EditorSearchOptions &opts,
                                                const QByteArray &replacementUtf8,
                                                const std::shared_ptr<std::atomic<bool>> &cancelFlag,
                                                const std::shared_ptr<std::atomic<int>> &progressCounter = {});

    static QByteArray expandReplacement(const QByteArray &textUtf8,
                                        const QByteArray &queryUtf8,
                                        const EditorSearchOptions &opts,
                                        const EditorSearchMatch &match,
                                        const QByteArray &replacementUtf8);
};

// Barra non modale Trova / Sostituisci (istanziata in modo pigro al primo utilizzo).
class FindReplaceBar : public QWidget {
    Q_OBJECT
public:
    explicit FindReplaceBar(QWidget *parent = nullptr);
    ~FindReplaceBar() override;

    void attachEditor(LatexEditor *editor);
    void openForEditor(LatexEditor *editor, bool replaceMode);
    void closeBar();

    bool isReplaceMode() const { return m_replaceMode; }
    void setReplaceMode(bool on);

    void findNext();
    void findPrevious();
    bool replaceOne();
    int replaceAll();
    void cancelReplaceAll();

    void applyTheme();

    // Accesso per test automatici e benchmark
    QLineEdit *findInput() const { return m_findEdit; }
    QLineEdit *replaceInput() const { return m_replaceEdit; }
    QToolButton *caseButton() const { return m_caseBtn; }
    QToolButton *wordButton() const { return m_wordBtn; }
    QToolButton *regexButton() const { return m_regexBtn; }
    QToolButton *prevButton() const { return m_prevBtn; }
    QToolButton *nextButton() const { return m_nextBtn; }
    QToolButton *closeButton() const { return m_closeBtn; }
    QToolButton *toggleReplaceButton() const { return m_toggleReplaceBtn; }
    QPushButton *replaceButton() const { return m_replaceBtn; }
    QPushButton *replaceAllButton() const { return m_replaceAllBtn; }
    QPushButton *cancelReplaceButton() const { return m_cancelReplaceBtn; }
    QLabel *countLabel() const { return m_countLabel; }
    int totalMatchCount() const { return m_totalCount; }
    int currentMatchIndex() const { return m_currentIndex; }
    bool lastHadComplexityLimit() const { return m_complexityLimitHit; }
    bool lastHadInvalidRegex() const { return m_invalidRegex; }
    bool isSearchRunning() const { return m_searchRunning; }
    bool isReplaceRunning() const { return m_replaceRunning; }

signals:
    void firstMatchLocated(quint64 gen, int startByte, int lengthByte);
    void searchFinished(quint64 gen, int totalMatches, bool errorOrLimit);
    void replaceAllFinished(quint64 gen, int replacedCount, bool cancelledOrError);
    void closed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    bool focusNextPrevChild(bool next) override;

private:
    struct SearchJobOutput {
        quint64 gen = 0;
        quint64 docRevision = 0;
        QString query;
        EditorSearchOptions opts;
        int originCursorPos = 0;
        bool jumpToNearest = false;
        EditorSearchResult result;
    };
    struct ReplaceJobOutput {
        quint64 gen = 0;
        quint64 docRevision = 0;
        QPointer<LatexEditor> targetEditor;
        EditorReplaceAllPlan plan;
    };

    void startAsyncSearch(bool jumpToNearest);
    void cancelPendingSearch();
    void cancelPendingReplace();
    void invalidateMatches();
    bool matchesAreCurrent() const;
    void onFirstMatchAsync(quint64 gen, EditorSearchMatch match, bool jumpToNearest);
    void onSearchCompletedAsync(SearchJobOutput out);
    void onReplaceCompletedAsync(ReplaceJobOutput out);
    void selectMatchAtIndex(int index, bool scroll);
    void updateVisibleHighlights();
    void updateCountLabel();
    void updateReadOnlyState();
    EditorSearchOptions currentOptions() const;
    int findNearestMatchIndex(int bytePos, bool forward) const;
    QByteArray editorUtf8Snapshot();
    void clearTextSnapshotCache();

    quint64 m_barId = 0;
    QPointer<LatexEditor> m_editor;
    QWidget *m_replaceRow = nullptr;
    QToolButton *m_toggleReplaceBtn = nullptr;
    QLineEdit *m_findEdit = nullptr;
    QToolButton *m_caseBtn = nullptr;
    QToolButton *m_wordBtn = nullptr;
    QToolButton *m_regexBtn = nullptr;
    QLabel *m_countLabel = nullptr;
    QToolButton *m_prevBtn = nullptr;
    QToolButton *m_nextBtn = nullptr;
    QToolButton *m_closeBtn = nullptr;

    QLineEdit *m_replaceEdit = nullptr;
    QPushButton *m_replaceBtn = nullptr;
    QPushButton *m_replaceAllBtn = nullptr;
    QPushButton *m_cancelReplaceBtn = nullptr;

    bool m_replaceMode = false;
    bool m_searchRunning = false;
    bool m_replaceRunning = false;
    bool m_capped = false;
    bool m_invalidRegex = false;
    bool m_complexityLimitHit = false;
    QString m_errorMessage;

    quint64 m_searchGen = 0;
    std::shared_ptr<std::atomic<bool>> m_cancelFlag;
    QFutureWatcher<SearchJobOutput> m_searchWatcher;

    quint64 m_replaceGen = 0;
    std::shared_ptr<std::atomic<bool>> m_replaceCancelFlag;
    std::shared_ptr<std::atomic<int>> m_replaceProgress;
    QFutureWatcher<ReplaceJobOutput> m_replaceWatcher;
    QTimer m_replaceProgressTimer;

    bool m_matchesValid = false;
    quint64 m_matchesDocRevision = ~0ULL;
    QString m_matchesQuery;
    EditorSearchOptions m_matchesOpts;
    QVector<EditorSearchMatch> m_matches;
    int m_totalCount = 0;
    int m_currentIndex = -1;
    EditorSearchMatch m_provisionalFirst{-1, 0};

    QTimer m_editReSearchTimer;
    QMetaObject::Connection m_textConn;
    QMetaObject::Connection m_viewportConn;

    // Cache temporanea dello snapshot UTF-8 per la sola revisione attiva mentre la barra è aperta
    // (azzerata subito alla chiusura o alla modifica: zero memoria trattenuta, zero copie ripetute su 10 MB).
    QPointer<LatexEditor> m_cachedTextEditor;
    quint64 m_cachedTextRev = ~0ULL;
    QByteArray m_cachedTextUtf8;
};

// Dialogo leggero "Vai alla riga" (Ctrl+G), supporta "riga" e "riga:colonna".
class GotoLineDialog : public QDialog {
    Q_OBJECT
public:
    explicit GotoLineDialog(LatexEditor *editor, QWidget *parent = nullptr);

    QLineEdit *lineInput() const { return m_input; }
    static bool parseTarget(const QString &text, int maxLines, int &outLine1Based, int &outCol0Based);
    void applyTheme();

private:
    void onAccepted();
    void updateValidation();

    QPointer<LatexEditor> m_editor;
    int m_maxLines = 1;
    QLabel *m_promptLabel = nullptr;
    QLineEdit *m_input = nullptr;
    QLabel *m_errorLabel = nullptr;
    QPushButton *m_goBtn = nullptr;
    QPushButton *m_cancelBtn = nullptr;
};

// Popola il menu Modifica completo (Annulla, Ripeti, Taglia, Copia, Incolla, Seleziona tutto,
// Trova, Sostituisci, Trova successivo/precedente, Vai alla riga, Cerca file Ctrl+P,
// Cerca nel progetto, Cambia linguaggio Ctrl+L, Commenta, Chiusura automatica) e mantiene
// sincronizzato lo stato abilitato di ogni voce in base all'editor o QLineEdit attivo.
class EditMenuController : public QObject {
    Q_OBJECT
public:
    struct Callbacks {
        std::function<LatexEditor *()> activeEditor;
        std::function<PdfDocumentTab *()> activePdfTab;
        std::function<bool()> isActiveReady;
        std::function<void(bool replaceMode)> openFind;
        std::function<void()> findNext;
        std::function<void()> findPrev;
        std::function<void()> openGotoLine;
        std::function<void()> openQuickOpen;
        std::function<void()> openProjectSearch;
        std::function<void()> openLanguageSelector;
        std::function<void(bool on)> setAutoCloseAll;
    };

    EditMenuController(QMenu *editMenu, Callbacks cb, QObject *parent = nullptr);
    void refreshEnabledState();
    bool isAutoCloseChecked() const;

private:
    Callbacks m_cb;
    QAction *m_undoAct = nullptr;
    QAction *m_redoAct = nullptr;
    QAction *m_cutAct = nullptr;
    QAction *m_copyAct = nullptr;
    QAction *m_pasteAct = nullptr;
    QAction *m_selectAllAct = nullptr;
    QAction *m_findAct = nullptr;
    QAction *m_replaceAct = nullptr;
    QAction *m_findNextAct = nullptr;
    QAction *m_findPrevAct = nullptr;
    QAction *m_gotoLineAct = nullptr;
    QAction *m_commentAct = nullptr;
    QAction *m_autoCloseAct = nullptr;
};
