#pragma once

#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QWidget>

#include <atomic>
#include <memory>

class QCheckBox;
class QLabel;
class QLineEdit;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

struct SearchMatch {
    QString relPath;
    int line = 1;
    int col = 1;
    QString preview;
};

// Ricerca nel contenuto (Ctrl+Shift+F):
// usa ripgrep asincrono (--vimgrep) con streaming progressivo dei primi risultati
// e fallback worker C++ se ripgrep non è disponibile. Sempre annullabile.
class SearchPanel : public QWidget {
    Q_OBJECT
public:
    explicit SearchPanel(QWidget *parent = nullptr);
    ~SearchPanel() override;

    void setRootPath(const QString &dirPath);
    void focusSearchInput(const QString &initialQuery = {});
    void startSearch(const QString &query);
    void cancelSearch();

    int matchCount() const { return m_totalMatches; }
    bool isSearching() const { return m_searching; }

    QLineEdit *queryEdit() const { return m_queryEdit; }
    QTreeWidget *resultsTree() const { return m_tree; }

signals:
    void matchActivated(const QString &absPath, int line1Based, int col0Based);
    void searchFinished(int matchCount);

private:
    void appendMatches(const QVector<SearchMatch> &matches);
    QTreeWidgetItem *fileGroupItem(const QString &relPath);

    QString m_rootPath;
    bool m_searching = false;
    int m_totalMatches = 0;
    QByteArray m_rgBuf;
    QHash<QString, QTreeWidgetItem *> m_fileItems;

    QLineEdit *m_queryEdit = nullptr;
    QCheckBox *m_caseBox = nullptr;
    QCheckBox *m_regexBox = nullptr;
    QCheckBox *m_wordBox = nullptr;
    QToolButton *m_stopBtn = nullptr;
    QLabel *m_statusLabel = nullptr;
    QTreeWidget *m_tree = nullptr;

    QTimer m_debounce;
    QPointer<QProcess> m_rgProc;
    std::shared_ptr<std::atomic<bool>> m_cancelFlag;
};
