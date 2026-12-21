#pragma once

#include <QCollator>
#include <QFileSystemWatcher>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QTreeWidget>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <memory>

class QLabel;
class QToolButton;

class ExplorerTreeWidget : public QTreeWidget {
    Q_OBJECT
public:
    explicit ExplorerTreeWidget(QWidget *parent = nullptr);

signals:
    void dragDestinationChanged(const QString &destDir);
    void itemMoved(const QString &sourcePath, const QString &destDir);

protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragMoveEvent(QDragMoveEvent *e) override;
    void dragLeaveEvent(QDragLeaveEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    QString targetDirForPos(const QPoint &pos) const;
};

// Pannello albero dei file (spec §4):
// - cartelle prima dei file, ordinamento naturale, rami a figlio singolo accorpati;
// - cartelle generate escluse per default con pulsante "Mostra esclusi";
// - "+" accetta percorsi con sottocartelle (es. src/automi/dfa.c);
// - F2 rinomina, drag & drop con anteprima destinazione, eliminazione nel cestino o conferma esplicita;
// - menu cartella con "Apri terminale qui".
class FileExplorer : public QWidget {
    Q_OBJECT
public:
    explicit FileExplorer(QWidget *parent = nullptr);
    ~FileExplorer() override;

    void setRootPath(const QString &dirPath);
    QString rootPath() const { return m_rootPath; }

    void setShowExcluded(bool show);
    bool showExcluded() const { return m_showExcluded; }

    void setCompactFolders(bool compact);
    bool compactFolders() const { return m_compactFolders; }

    // Operazioni dirette (usate anche da test e scorciatoie).
    QString createPath(const QString &relativePath, bool asDirectory = false, QString *error = nullptr);
    bool renamePath(const QString &oldAbsPath, const QString &newName, QString *newAbsPathOut = nullptr, QString *error = nullptr);
    bool movePath(const QString &srcAbsPath, const QString &destDirAbsPath, QString *newAbsPathOut = nullptr, QString *error = nullptr);
    bool deletePath(const QString &absPath, bool allowPermanentWithoutPrompt = false, QString *error = nullptr);

    void refresh();

    QStringList expandedRelativePaths() const;
    void restoreExpandedPaths(const QStringList &relPaths);

    // Funzioni di utilità testabili.
    static bool isExcludedDirName(const QString &name);
    static int naturalCompare(const QString &a, const QString &b);

    ExplorerTreeWidget *tree() const { return m_tree; }

signals:
    void fileSingleClicked(const QString &absPath);
    void fileDoubleClicked(const QString &absPath);
    void fileCreated(const QString &absPath);
    void pathRenamed(const QString &oldAbsPath, const QString &newAbsPath);
    void pathDeleted(const QString &absPath);
    void openTerminalRequested(const QString &dirPath);
    void refreshFinished();

private:
    struct ScannedEntry {
        QString label;
        QString absPath;
        bool isDir = false;
    };
    struct BatchJob {
        QString parentAbsPath;
        QString dirPath;
        quint64 gen = 0;
        QString selectAfter;
        QVector<ScannedEntry> entries;
        int nextIndex = 0;
        bool cleared = false;
    };
    static QVector<ScannedEntry> scanDirectoryWorker(const QString &dirPath,
                                                     bool showExcluded,
                                                     bool compactFolders,
                                                     const std::shared_ptr<std::atomic<bool>> &cancel);
    void populateDirectoryAsync(const QString &parentAbsPath, const QString &dirPath, quint64 gen,
                                const QString &selectAfter = {});
    void enqueueBatchJob(BatchJob job);
    void processNextBatchChunk();
    void scheduleGarbageDrain(QList<QTreeWidgetItem *> items);
    void drainGarbageItems();
    void unregisterSubtree(QTreeWidgetItem *item);
    QTreeWidgetItem *findItemByPath(const QString &absPath) const;
    void onItemExpanded(QTreeWidgetItem *item);
    void onItemCollapsed(QTreeWidgetItem *item);
    void onContextMenu(const QPoint &pos);
    void promptNewFile(const QString &baseDir);
    void promptNewFolder(const QString &baseDir);
    void promptRenameSelected();
    void promptDeleteSelected();
    QString selectedDirectory() const;
    QString currentSelectedPath() const;
    void collectExpanded(QTreeWidgetItem *item, QStringList &out) const;
    void applyExpanded(QTreeWidgetItem *item, const QSet<QString> &wanted);
    void watchDir(const QString &dirPath);

    QString m_rootPath;
    bool m_showExcluded = false;
    bool m_compactFolders = true;
    quint64 m_treeGen = 0;
    std::shared_ptr<std::atomic<bool>> m_cancelFlag;
    QVector<BatchJob> m_pendingBatches;
    bool m_batchScheduled = false;
    QList<QTreeWidgetItem *> m_garbageItems;
    bool m_garbageDrainScheduled = false;
    QSet<QString> m_wantedExpanded;
    QHash<QString, QTreeWidgetItem *> m_itemByPath;

    QLabel *m_titleLabel = nullptr;
    QLabel *m_dropBanner = nullptr;
    QToolButton *m_addBtn = nullptr;
    QToolButton *m_excludedBtn = nullptr;
    QToolButton *m_refreshBtn = nullptr;
    ExplorerTreeWidget *m_tree = nullptr;

    QFileSystemWatcher m_watcher;
    QTimer m_refreshTimer;
    QSet<QString> m_watchedDirs;
};
