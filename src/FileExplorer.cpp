#include "FileExplorer.h"
#include "Clock.h"
#include "Icons.h"

#include "ItalianDialogs.h"
#include "ThemeManager.h"

#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QSaveFile>
#include <QShortcut>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace {
constexpr int kPathRole = Qt::UserRole + 1;
constexpr int kIsDirRole = Qt::UserRole + 2;
constexpr int kLoadedRole = Qt::UserRole + 3;
} // namespace

// ------------------------------------------------------------------ ExplorerTreeWidget

ExplorerTreeWidget::ExplorerTreeWidget(QWidget *parent) : QTreeWidget(parent)
{
    setHeaderHidden(true);
    setAnimated(false);
    setIndentation(16);
    setUniformRowHeights(true);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setDragEnabled(true);
    setAcceptDrops(true);
    setDropIndicatorShown(true);
    setDragDropMode(QAbstractItemView::InternalMove);
    setDefaultDropAction(Qt::MoveAction);
}

QString ExplorerTreeWidget::targetDirForPos(const QPoint &pos) const
{
    QTreeWidgetItem *it = itemAt(pos);
    if (!it)
        return property("rootPath").toString();
    const QString p = it->data(0, kPathRole).toString();
    if (it->data(0, kIsDirRole).toBool())
        return p;
    return QFileInfo(p).absolutePath();
}

void ExplorerTreeWidget::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->source() == this) {
        e->acceptProposedAction();
        return;
    }
    e->ignore();
}

void ExplorerTreeWidget::dragMoveEvent(QDragMoveEvent *e)
{
    if (e->source() != this) {
        e->ignore();
        return;
    }
    const QString dest = targetDirForPos(e->position().toPoint());
    emit dragDestinationChanged(dest);
    QTreeWidget::dragMoveEvent(e);
    e->acceptProposedAction();
}

void ExplorerTreeWidget::dragLeaveEvent(QDragLeaveEvent *e)
{
    emit dragDestinationChanged({});
    QTreeWidget::dragLeaveEvent(e);
}

void ExplorerTreeWidget::dropEvent(QDropEvent *e)
{
    emit dragDestinationChanged({});
    if (e->source() != this) {
        e->ignore();
        return;
    }
    QTreeWidgetItem *srcItem = currentItem();
    if (!srcItem) {
        e->ignore();
        return;
    }
    const QString srcPath = srcItem->data(0, kPathRole).toString();
    const QString destDir = targetDirForPos(e->position().toPoint());
    e->accept();
    if (!srcPath.isEmpty() && !destDir.isEmpty())
        emit itemMoved(srcPath, destDir);
}

// ------------------------------------------------------------------ FileExplorer

FileExplorer::FileExplorer(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Intestazione compatta
    auto *header = new QWidget;
    auto *hl = new QHBoxLayout(header);
    hl->setContentsMargins(8, 4, 4, 4);
    hl->setSpacing(2);

    m_titleLabel = new QLabel(tr("FILE"));
    m_titleLabel->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 11px;"));
    hl->addWidget(m_titleLabel, 1);

    m_addBtn = new QToolButton;
    Icons::bind(m_addBtn, Icons::Id::Plus);
    m_addBtn->setToolTip(tr("Nuovo file (accetta anche percorsi come src/automi/dfa.c)"));
    connect(m_addBtn, &QToolButton::clicked, this, [this] { promptNewFile(selectedDirectory()); });
    hl->addWidget(m_addBtn);

    m_excludedBtn = new QToolButton;
    m_excludedBtn->setText(tr("Esclusi"));
    m_excludedBtn->setCheckable(true);
    m_excludedBtn->setToolTip(tr("Mostra esclusi (target, .venv, node_modules, build, …)"));
    connect(m_excludedBtn, &QToolButton::toggled, this, &FileExplorer::setShowExcluded);
    hl->addWidget(m_excludedBtn);

    m_refreshBtn = new QToolButton;
    Icons::bind(m_refreshBtn, Icons::Id::Refresh);
    m_refreshBtn->setToolTip(tr("Aggiorna albero dei file"));
    connect(m_refreshBtn, &QToolButton::clicked, this, &FileExplorer::refresh);
    hl->addWidget(m_refreshBtn);

    layout->addWidget(header);

    m_dropBanner = new QLabel;
    m_dropBanner->setContentsMargins(8, 3, 8, 3);
    m_dropBanner->hide();
    layout->addWidget(m_dropBanner);

    m_tree = new ExplorerTreeWidget;
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_tree, 1);

    connect(m_tree, &QTreeWidget::itemExpanded, this, &FileExplorer::onItemExpanded);
    connect(m_tree, &QTreeWidget::itemCollapsed, this, &FileExplorer::onItemCollapsed);
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it, int) {
        if (!it || it->data(0, kIsDirRole).toBool())
            return;
        const QString p = it->data(0, kPathRole).toString();
        if (!p.isEmpty())
            emit fileSingleClicked(p);
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it, int) {
        if (!it || it->data(0, kIsDirRole).toBool())
            return;
        const QString p = it->data(0, kPathRole).toString();
        if (!p.isEmpty())
            emit fileDoubleClicked(p);
    });
    connect(m_tree, &QWidget::customContextMenuRequested, this, &FileExplorer::onContextMenu);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        const QIcon dirIcon = Icons::icon(Icons::Id::Folder);
        const QIcon fileIcon = Icons::icon(Icons::Id::File);
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            (*it)->setIcon(0, (*it)->data(0, kIsDirRole).toBool() ? dirIcon : fileIcon);
    });
    connect(m_tree, &ExplorerTreeWidget::dragDestinationChanged, this, [this](const QString &dest) {
        if (dest.isEmpty() || m_rootPath.isEmpty()) {
            m_dropBanner->hide();
        } else {
            const QString rel = QDir(m_rootPath).relativeFilePath(dest);
            const ThemePalette &pal = ThemeManager::instance().palette();
            m_dropBanner->setStyleSheet(QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3;")
                                            .arg(pal.infoBannerBg.name(), pal.infoBannerFg.name(), pal.infoBannerBorder.name()));
            m_dropBanner->setText(tr("Sposta in: %1").arg(rel == "." ? QDir(m_rootPath).dirName() : rel));
            m_dropBanner->show();
        }
    });
    connect(m_tree, &ExplorerTreeWidget::itemMoved, this, [this](const QString &src, const QString &destDir) {
        QString err;
        if (!movePath(src, destDir, nullptr, &err) && !err.isEmpty())
            QMessageBox::warning(this, tr("Spostamento non riuscito"), err);
    });

    auto *f2 = new QShortcut(Qt::Key_F2, m_tree, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
    connect(f2, &QShortcut::activated, this, &FileExplorer::promptRenameSelected);

    auto *del = new QShortcut(Qt::Key_Delete, m_tree, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
    connect(del, &QShortcut::activated, this, &FileExplorer::promptDeleteSelected);

    m_cancelFlag = std::make_shared<std::atomic<bool>>(false);

    m_refreshTimer.setSingleShot(true);
    m_refreshTimer.setInterval(250);
    connect(&m_refreshTimer, &QTimer::timeout, this, &FileExplorer::refresh);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_refreshTimer.start(); });
}

FileExplorer::~FileExplorer()
{
    // #24: sgancia la chiusura dalle scansioni pendenti (mai waitForDone() bloccante nel distruttore!)
    ++m_treeGen;
    m_pendingBatches.clear();
    qDeleteAll(m_garbageItems);
    m_garbageItems.clear();
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
}

bool FileExplorer::isExcludedDirName(const QString &name)
{
    static const QSet<QString> excluded{
        QStringLiteral(".git"),        QStringLiteral(".hg"),          QStringLiteral(".svn"),
        QStringLiteral("target"),      QStringLiteral(".venv"),        QStringLiteral("venv"),
        QStringLiteral("node_modules"),QStringLiteral("__pycache__"),  QStringLiteral("build"),
        QStringLiteral(".cache"),      QStringLiteral(".deps"),        QStringLiteral(".dev"),
        QStringLiteral(".lesto"),      QStringLiteral("_minted"),      QStringLiteral(".mypy_cache"),
        QStringLiteral(".pytest_cache"),QStringLiteral(".ruff_cache")
    };
    return excluded.contains(name);
}

int FileExplorer::naturalCompare(const QString &a, const QString &b)
{
    // Ordinamento naturale indipendente dalla lingua di sistema (QCollator non ordina i numeri con il locale C/POSIX):
    // le sequenze di cifre si confrontano per valore, il resto senza distinzione di maiuscole.
    const QChar *pa = a.constData(), *ea = pa + a.size();
    const QChar *pb = b.constData(), *eb = pb + b.size();
    while (pa < ea && pb < eb) {
        if (pa->isDigit() && pb->isDigit()) {
            const QChar *sa = pa, *sb = pb;
            while (sa < ea && *sa == QLatin1Char('0'))
                ++sa;
            while (sb < eb && *sb == QLatin1Char('0'))
                ++sb;
            const QChar *na = sa, *nb = sb;
            while (na < ea && na->isDigit())
                ++na;
            while (nb < eb && nb->isDigit())
                ++nb;
            if (const qsizetype la = na - sa, lb = nb - sb; la != lb)
                return la < lb ? -1 : 1;
            for (; sa < na; ++sa, ++sb)
                if (*sa != *sb)
                    return sa->unicode() < sb->unicode() ? -1 : 1;
            // Stesso valore: meno zeri iniziali prima ("1" < "01").
            if (const qsizetype za = na - pa, zb = nb - pb; za != zb)
                return za < zb ? -1 : 1;
            pa = na;
            pb = nb;
            continue;
        }
        const char16_t ca = pa->toCaseFolded().unicode(), cb = pb->toCaseFolded().unicode();
        if (ca != cb)
            return ca < cb ? -1 : 1;
        ++pa;
        ++pb;
    }
    if (pa != ea || pb != eb)
        return pa == ea ? -1 : 1;
    // Uguali a meno di maiuscole: ordine stabile e deterministico.
    return QString::compare(a, b, Qt::CaseSensitive) < 0 ? -1 : (a == b ? 0 : 1);
}

void FileExplorer::setRootPath(const QString &dirPath)
{
    ++m_treeGen;
    m_wantedExpanded.clear();
    m_rootPath = dirPath.isEmpty() ? QString() : QDir(dirPath).absolutePath();
    m_tree->setProperty("rootPath", m_rootPath);
    if (!m_watchedDirs.isEmpty()) {
        m_watcher.removePaths(m_watchedDirs.values());
        m_watchedDirs.clear();
    }
    m_tree->clear();
    m_itemByPath.clear();
    if (m_rootPath.isEmpty()) {
        m_titleLabel->setText(tr("FILE"));
        return;
    }
    m_titleLabel->setText(QDir(m_rootPath).dirName().toUpper());
    refresh();
}

void FileExplorer::setShowExcluded(bool show)
{
    if (m_showExcluded == show)
        return;
    m_showExcluded = show;
    QSignalBlocker b(m_excludedBtn);
    m_excludedBtn->setChecked(show);
    refresh();
}

void FileExplorer::setCompactFolders(bool compact)
{
    if (m_compactFolders == compact)
        return;
    m_compactFolders = compact;
    refresh();
}

void FileExplorer::watchDir(const QString &dirPath)
{
    if (m_watchedDirs.size() >= 128 || m_watchedDirs.contains(dirPath))
        return;
    if (m_watcher.addPath(dirPath))
        m_watchedDirs.insert(dirPath);
}

QVector<FileExplorer::ScannedEntry> FileExplorer::scanDirectoryWorker(const QString &dirPath,
                                                                      bool showExcluded,
                                                                      bool compactFolders,
                                                                      const std::shared_ptr<std::atomic<bool>> &cancel)
{
    QVector<ScannedEntry> out;
    if (dirPath.isEmpty() || (cancel && cancel->load(std::memory_order_relaxed)))
        return out;
    QDir dir(dirPath);
    if (!dir.exists())
        return out;
    QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot;
    if (showExcluded)
        filters |= QDir::Hidden;
    const QFileInfoList entries = dir.entryInfoList(filters);
    if (cancel && cancel->load(std::memory_order_relaxed))
        return out;

    QFileInfoList dirs, files;
    dirs.reserve(entries.size());
    files.reserve(entries.size());
    for (const QFileInfo &fi : entries) {
        const QString name = fi.fileName();
        if (!showExcluded) {
            if (fi.isDir() && isExcludedDirName(name))
                continue;
            if (name.startsWith('.') && name != QLatin1String(".gitignore") && name != QLatin1String(".github"))
                continue;
        }
        if (fi.isDir())
            dirs << fi;
        else
            files << fi;
    }

    if (cancel && cancel->load(std::memory_order_relaxed))
        return out;
    auto sortFn = [](const QFileInfo &a, const QFileInfo &b) {
        return naturalCompare(a.fileName(), b.fileName()) < 0;
    };
    std::sort(dirs.begin(), dirs.end(), sortFn);
    std::sort(files.begin(), files.end(), sortFn);

    out.reserve(dirs.size() + files.size());
    // Cartelle prima dei file, con accorpamento rami a figlio singolo (spec §4) eseguito sul worker thread (#24)!
    for (const QFileInfo &fi : dirs) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return {};
        QString label = fi.fileName();
        QString currentPath = fi.absoluteFilePath();

        if (compactFolders) {
            int depth = 0;
            while (depth < 8) {
                QDir sub(currentPath);
                const QFileInfoList subEntries = sub.entryInfoList(filters);
                QFileInfoList visible;
                for (const QFileInfo &sfi : subEntries) {
                    if (!showExcluded && ((sfi.isDir() && isExcludedDirName(sfi.fileName())) ||
                                          (sfi.fileName().startsWith('.') && sfi.fileName() != QLatin1String(".gitignore"))))
                        continue;
                    visible << sfi;
                }
                if (visible.size() == 1 && visible.first().isDir()) {
                    label += QLatin1Char('/') + visible.first().fileName();
                    currentPath = visible.first().absoluteFilePath();
                    ++depth;
                } else {
                    break;
                }
            }
        }
        out.push_back({label, currentPath, true});
    }

    for (const QFileInfo &fi : files)
        out.push_back({fi.fileName(), fi.absoluteFilePath(), false});

    return out;
}

void FileExplorer::unregisterSubtree(QTreeWidgetItem *item)
{
    if (!item)
        return;
    const QString path = item->data(0, kPathRole).toString();
    if (!path.isEmpty() && m_itemByPath.value(path) == item)
        m_itemByPath.remove(path);
    for (int i = 0; i < item->childCount(); ++i)
        unregisterSubtree(item->child(i));
}

QTreeWidgetItem *FileExplorer::findItemByPath(const QString &absPath) const
{
    if (absPath.isEmpty())
        return nullptr;
    return m_itemByPath.value(absPath, nullptr);
}

void FileExplorer::scheduleGarbageDrain(QList<QTreeWidgetItem *> items)
{
    if (items.isEmpty())
        return;
    m_garbageItems.append(items);
    if (!m_garbageDrainScheduled) {
        m_garbageDrainScheduled = true;
        QTimer::singleShot(0, this, &FileExplorer::drainGarbageItems);
    }
}

void FileExplorer::drainGarbageItems()
{
    m_garbageDrainScheduled = false;
    constexpr double kBudgetMs = 4.0;
    const double t0 = Clock::nowMs();
    int deleted = 0;
    while (!m_garbageItems.isEmpty()) {
        QTreeWidgetItem *it = m_garbageItems.takeLast();
        // #24: stacca prima i figli di una cartella espansa grande in coda così la distruzione
        // rispetta sempre il budget per tick senza eliminare migliaia di discendenti in un solo delete!
        if (it->childCount() > 0) {
            const QList<QTreeWidgetItem *> kids = it->takeChildren();
            m_garbageItems.append(kids);
        }
        delete it;
        if ((++deleted & 0x3F) == 0 && (Clock::nowMs() - t0) >= kBudgetMs)
            break;
    }
    if (!m_garbageItems.isEmpty()) {
        m_garbageDrainScheduled = true;
        QTimer::singleShot(0, this, &FileExplorer::drainGarbageItems);
    }
}

void FileExplorer::enqueueBatchJob(BatchJob job)
{
    m_pendingBatches.push_back(std::move(job));
    if (!m_batchScheduled) {
        m_batchScheduled = true;
        QTimer::singleShot(0, this, &FileExplorer::processNextBatchChunk);
    }
}

void FileExplorer::processNextBatchChunk()
{
    m_batchScheduled = false;
    constexpr int kSubBatchSize = 60;
    constexpr double kTickBudgetMs = 6.0; // budget temporale stretto per mantenere la GUI reattiva (< 16 ms)
    const double tickStart = Clock::nowMs();

    while (!m_pendingBatches.isEmpty()) {
        BatchJob &job = m_pendingBatches.first();
        if (job.gen != m_treeGen) {
            m_pendingBatches.removeFirst();
            continue;
        }
        QTreeWidgetItem *parentItem = nullptr;
        if (!job.parentAbsPath.isEmpty()) {
            parentItem = findItemByPath(job.parentAbsPath);
            if (!parentItem) {
                m_pendingBatches.removeFirst();
                continue;
            }
        } else if (job.dirPath != m_rootPath) {
            m_pendingBatches.removeFirst();
            continue;
        }

        const QIcon dirIcon = Icons::icon(Icons::Id::Folder);
        const QIcon fileIcon = Icons::icon(Icons::Id::File);

        m_tree->setUpdatesEnabled(false);
        if (!job.cleared) {
            // #24: stacca i vecchi elementi in un colpo O(1) sul modello e li distrugge a lotti asincroni
            // fuori dal tick corrente, evitando blocchi GUI sul secondo refresh di alberi grandi!
            if (!parentItem) {
                QList<QTreeWidgetItem *> old = m_tree->invisibleRootItem()->takeChildren();
                m_itemByPath.clear();
                scheduleGarbageDrain(std::move(old));
            } else {
                QList<QTreeWidgetItem *> old = parentItem->takeChildren();
                for (QTreeWidgetItem *ch : old)
                    unregisterSubtree(ch);
                scheduleGarbageDrain(std::move(old));
            }
            job.cleared = true;
        }

        while (job.nextIndex < job.entries.size()) {
            const int endIdx = qMin(job.nextIndex + kSubBatchSize, int(job.entries.size()));
            QList<QTreeWidgetItem *> chunk;
            chunk.reserve(endIdx - job.nextIndex);
            for (int i = job.nextIndex; i < endIdx; ++i) {
                const ScannedEntry &e = job.entries.at(i);
                auto *item = new QTreeWidgetItem;
                item->setText(0, e.label);
                item->setIcon(0, e.isDir ? dirIcon : fileIcon);
                item->setData(0, kPathRole, e.absPath);
                item->setData(0, kIsDirRole, e.isDir);
                if (e.isDir) {
                    item->setData(0, kLoadedRole, false);
                    item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
                }
                item->setToolTip(0, e.absPath);
                m_itemByPath.insert(e.absPath, item);
                chunk.append(item);
            }
            if (!chunk.isEmpty()) {
                if (parentItem)
                    parentItem->addChildren(chunk);
                else
                    m_tree->addTopLevelItems(chunk);
            }
            job.nextIndex = endIdx;
            if (Clock::nowMs() - tickStart >= kTickBudgetMs)
                break;
        }
        m_tree->setUpdatesEnabled(true);

        if (job.nextIndex < job.entries.size()) {
            m_batchScheduled = true;
            QTimer::singleShot(0, this, &FileExplorer::processNextBatchChunk);
            return;
        }

        if (parentItem)
            parentItem->setData(0, kLoadedRole, true);
        const QString parentAbs = job.parentAbsPath;
        const QString selectAfter = job.selectAfter;
        m_pendingBatches.removeFirst();

        // #24: ripristina le cartelle espanse in O(|m_wantedExpanded|) tramite m_itemByPath
        // invece di scandire tutti i N figli dell'albero in un solo turno GUI!
        if (!m_wantedExpanded.isEmpty()) {
            const QSet<QString> wantedCopy = m_wantedExpanded;
            const QDir rootDir(m_rootPath);
            for (const QString &relWanted : wantedCopy) {
                const QString absWanted =
                    QFileInfo(relWanted).isAbsolute() ? relWanted : QDir::cleanPath(rootDir.filePath(relWanted));
                QTreeWidgetItem *it = findItemByPath(absWanted);
                if (it && it->data(0, kIsDirRole).toBool() && !it->isExpanded()) {
                    const bool belongsHere = parentItem ? (it->parent() == parentItem) : (it->parent() == nullptr);
                    if (belongsHere)
                        it->setExpanded(true);
                }
            }
        }
        if (!selectAfter.isEmpty()) {
            if (QTreeWidgetItem *sel = findItemByPath(selectAfter))
                m_tree->setCurrentItem(sel);
        }
        if (parentAbs.isEmpty())
            emit refreshFinished();

        if (!m_pendingBatches.isEmpty()) {
            m_batchScheduled = true;
            QTimer::singleShot(0, this, &FileExplorer::processNextBatchChunk);
        }
        return;
    }
}

void FileExplorer::populateDirectoryAsync(const QString &parentAbsPath, const QString &dirPath, quint64 gen,
                                          const QString &selectAfter)
{
    const bool showExcl = m_showExcluded;
    const bool compact = m_compactFolders;
    const auto cancel = m_cancelFlag;
    QPointer<FileExplorer> self(this);
    auto *watcher = new QFutureWatcher<QVector<ScannedEntry>>(nullptr);
    connect(watcher, &QFutureWatcher<QVector<ScannedEntry>>::finished, watcher,
            [self, watcher, parentAbsPath, dirPath, gen, selectAfter] {
                const QVector<ScannedEntry> entries = watcher->result();
                watcher->deleteLater();
                if (!self || gen != self->m_treeGen)
                    return;
                if (parentAbsPath.isEmpty() && dirPath != self->m_rootPath)
                    return;
                self->watchDir(dirPath);
                BatchJob job;
                job.parentAbsPath = parentAbsPath;
                job.dirPath = dirPath;
                job.gen = gen;
                job.selectAfter = selectAfter;
                job.entries = entries;
                self->enqueueBatchJob(std::move(job));
            });
    watcher->setFuture(QtConcurrent::run([dirPath, showExcl, compact, cancel] {
        return scanDirectoryWorker(dirPath, showExcl, compact, cancel);
    }));
}

void FileExplorer::refresh()
{
    if (m_rootPath.isEmpty())
        return;
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
    m_cancelFlag = std::make_shared<std::atomic<bool>>(false);
    m_pendingBatches.clear();

    // #24: m_wantedExpanded è già mantenuto incrementalmente da onItemExpanded/onItemCollapsed:
    // evita di percorrere decine di migliaia di figli sulla GUI ad ogni refresh!
    const QString selected = currentSelectedPath();

    const quint64 gen = ++m_treeGen;
    populateDirectoryAsync({}, m_rootPath, gen, selected);
}

void FileExplorer::onItemExpanded(QTreeWidgetItem *item)
{
    if (!item || !item->data(0, kIsDirRole).toBool())
        return;
    const QString path = item->data(0, kPathRole).toString();
    if (!m_rootPath.isEmpty() && !path.isEmpty())
        m_wantedExpanded.insert(QDir::cleanPath(QDir(m_rootPath).relativeFilePath(path)));
    if (item->data(0, kLoadedRole).toBool())
        return;
    item->setData(0, kLoadedRole, true);
    populateDirectoryAsync(path, path, m_treeGen);
}

void FileExplorer::onItemCollapsed(QTreeWidgetItem *item)
{
    // N14: rimuove la cartella richiusa (e le sottocartelle) da m_wantedExpanded così
    // nessun refresh successivo la riapre!
    if (!item || !item->data(0, kIsDirRole).toBool() || m_rootPath.isEmpty())
        return;
    const QString path = item->data(0, kPathRole).toString();
    if (path.isEmpty())
        return;
    const QString rel = QDir::cleanPath(QDir(m_rootPath).relativeFilePath(path));
    m_wantedExpanded.remove(rel);
    const QString prefix = rel + QLatin1Char('/');
    for (auto it = m_wantedExpanded.begin(); it != m_wantedExpanded.end();) {
        if (it->startsWith(prefix))
            it = m_wantedExpanded.erase(it);
        else
            ++it;
    }
}

QString FileExplorer::selectedDirectory() const
{
    QTreeWidgetItem *it = m_tree->currentItem();
    if (!it)
        return m_rootPath;
    const QString p = it->data(0, kPathRole).toString();
    return it->data(0, kIsDirRole).toBool() ? p : QFileInfo(p).absolutePath();
}

QString FileExplorer::currentSelectedPath() const
{
    QTreeWidgetItem *it = m_tree->currentItem();
    return it ? it->data(0, kPathRole).toString() : QString();
}

QString FileExplorer::createPath(const QString &relativePath, bool asDirectory, QString *error)
{
    if (m_rootPath.isEmpty()) {
        if (error)
            *error = tr("Nessuna cartella aperta.");
        return {};
    }
    QString clean = QDir::cleanPath(relativePath.trimmed());
    if (clean.isEmpty() || clean == QLatin1String(".") || clean.startsWith(QLatin1String(".."))) {
        if (error)
            *error = tr("Percorso non valido.");
        return {};
    }
    const bool dirWanted = asDirectory || relativePath.trimmed().endsWith('/');
    const QString absPath = QDir(m_rootPath).filePath(clean);
    if (dirWanted) {
        if (!QDir().mkpath(absPath)) {
            if (error)
                *error = tr("Impossibile creare la cartella %1").arg(clean);
            return {};
        }
        refresh();
        return absPath;
    }
    const QFileInfo fi(absPath);
    if (!QDir().mkpath(fi.absolutePath())) {
        if (error)
            *error = tr("Impossibile creare le cartelle intermedie per %1").arg(clean);
        return {};
    }
    if (!fi.exists()) {
        QSaveFile f(absPath);
        if (!f.open(QIODevice::WriteOnly) || !f.commit()) {
            if (error)
                *error = tr("Impossibile creare il file %1").arg(clean);
            return {};
        }
    }
    refresh();
    emit fileCreated(absPath);
    return absPath;
}

bool FileExplorer::renamePath(const QString &oldAbsPath, const QString &newName, QString *newAbsPathOut, QString *error)
{
    const QString trimmed = newName.trimmed();
    if (trimmed.isEmpty() || trimmed.contains('/') || trimmed.contains('\\')) {
        if (error)
            *error = tr("Nome non valido.");
        return false;
    }
    const QFileInfo fi(oldAbsPath);
    if (!fi.exists()) {
        if (error)
            *error = tr("Elemento inesistente.");
        return false;
    }
    const QString newAbsPath = QDir(fi.absolutePath()).filePath(trimmed);
    if (newAbsPath == oldAbsPath)
        return true;
    if (QFileInfo::exists(newAbsPath)) {
        if (error)
            *error = tr("Esiste già un elemento chiamato %1.").arg(trimmed);
        return false;
    }
    if (!QDir().rename(oldAbsPath, newAbsPath)) {
        if (error)
            *error = tr("Impossibile rinominare %1 in %2.").arg(fi.fileName(), trimmed);
        return false;
    }
    if (newAbsPathOut)
        *newAbsPathOut = newAbsPath;
    refresh();
    emit pathRenamed(oldAbsPath, newAbsPath);
    return true;
}

bool FileExplorer::movePath(const QString &srcAbsPath, const QString &destDirAbsPath, QString *newAbsPathOut, QString *error)
{
    const QFileInfo srcFi(srcAbsPath);
    const QFileInfo dstFi(destDirAbsPath);
    if (!srcFi.exists() || !dstFi.isDir())
        return false;
    const QString newAbs = QDir(dstFi.absoluteFilePath()).filePath(srcFi.fileName());
    if (newAbs == srcAbsPath)
        return true;
    if (srcFi.isDir() && (dstFi.absoluteFilePath() == srcFi.absoluteFilePath() ||
                          dstFi.absoluteFilePath().startsWith(srcFi.absoluteFilePath() + '/'))) {
        if (error)
            *error = tr("Impossibile spostare una cartella dentro se stessa.");
        return false;
    }
    if (QFileInfo::exists(newAbs)) {
        if (error)
            *error = tr("Nella cartella di destinazione esiste già %1.").arg(srcFi.fileName());
        return false;
    }
    if (!QDir().rename(srcAbsPath, newAbs)) {
        if (error)
            *error = tr("Impossibile spostare %1.").arg(srcFi.fileName());
        return false;
    }
    if (newAbsPathOut)
        *newAbsPathOut = newAbs;
    refresh();
    emit pathRenamed(srcAbsPath, newAbs);
    return true;
}

bool FileExplorer::deletePath(const QString &absPath, bool allowPermanentWithoutPrompt, QString *error)
{
    const QFileInfo fi(absPath);
    if (!fi.exists())
        return false;

    // 1) Prima prova il cestino di sistema (spec §4)
    QString trashedPath;
    if (QFile::moveToTrash(absPath, &trashedPath)) {
        refresh();
        emit pathDeleted(absPath);
        return true;
    }

    // 2) Se il cestino manca, richiede conferma esplicita per l'eliminazione definitiva
    if (!allowPermanentWithoutPrompt) {
        if (!ItalianDialogs::askConfirm(
                this, tr("Eliminazione definitiva"),
                tr("Il cestino non è disponibile per questo percorso.\n\n"
                   "Eliminare definitivamente «%1»? L'operazione non può essere annullata.")
                    .arg(fi.fileName()),
                tr("Elimina definitivamente"), true, true))
            return false;
    }

    bool ok = false;
    if (fi.isDir()) {
        QDir d(absPath);
        ok = d.removeRecursively();
    } else {
        ok = QFile::remove(absPath);
    }
    if (!ok) {
        if (error)
            *error = tr("Impossibile eliminare %1.").arg(fi.fileName());
        return false;
    }
    refresh();
    emit pathDeleted(absPath);
    return true;
}

void FileExplorer::promptNewFile(const QString &baseDir)
{
    if (m_rootPath.isEmpty())
        return;
    const QString relBase = (baseDir.isEmpty() || baseDir == m_rootPath)
                                ? QString()
                                : QDir(m_rootPath).relativeFilePath(baseDir) + '/';
    bool ok = false;
    const QString input = QInputDialog::getText(
        this, tr("Nuovo file"),
        tr("Percorso relativo (crea anche le cartelle intermedie, es. src/automi/dfa.c):"),
        QLineEdit::Normal, relBase, &ok);
    if (!ok || input.trimmed().isEmpty())
        return;
    QString err;
    if (createPath(input, false, &err).isEmpty() && !err.isEmpty())
        QMessageBox::warning(this, tr("Nuovo file"), err);
}

void FileExplorer::promptNewFolder(const QString &baseDir)
{
    if (m_rootPath.isEmpty())
        return;
    const QString relBase = (baseDir.isEmpty() || baseDir == m_rootPath)
                                ? QString()
                                : QDir(m_rootPath).relativeFilePath(baseDir) + '/';
    bool ok = false;
    const QString input = QInputDialog::getText(
        this, tr("Nuova cartella"), tr("Percorso della nuova cartella:"), QLineEdit::Normal, relBase, &ok);
    if (!ok || input.trimmed().isEmpty())
        return;
    QString err;
    if (createPath(input, true, &err).isEmpty() && !err.isEmpty())
        QMessageBox::warning(this, tr("Nuova cartella"), err);
}

void FileExplorer::promptRenameSelected()
{
    const QString path = currentSelectedPath();
    if (path.isEmpty())
        return;
    const QFileInfo fi(path);
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, tr("Rinomina"), tr("Nuovo nome per «%1»:").arg(fi.fileName()), QLineEdit::Normal, fi.fileName(), &ok);
    if (!ok || name.trimmed().isEmpty() || name == fi.fileName())
        return;
    QString err;
    if (!renamePath(path, name, nullptr, &err) && !err.isEmpty())
        QMessageBox::warning(this, tr("Rinomina non riuscita"), err);
}

void FileExplorer::promptDeleteSelected()
{
    const QString path = currentSelectedPath();
    if (path.isEmpty())
        return;
    QString err;
    if (!deletePath(path, false, &err) && !err.isEmpty())
        QMessageBox::warning(this, tr("Eliminazione non riuscita"), err);
}

void FileExplorer::onContextMenu(const QPoint &pos)
{
    if (m_rootPath.isEmpty())
        return;
    QTreeWidgetItem *it = m_tree->itemAt(pos);
    QString targetPath = it ? it->data(0, kPathRole).toString() : m_rootPath;
    bool isDir = it ? it->data(0, kIsDirRole).toBool() : true;
    const QString baseDir = isDir ? targetPath : QFileInfo(targetPath).absolutePath();

    QMenu menu(this);
    menu.addAction(tr("Nuovo file…"), this, [this, baseDir] { promptNewFile(baseDir); });
    menu.addAction(tr("Nuova cartella…"), this, [this, baseDir] { promptNewFolder(baseDir); });
    menu.addSeparator();
    menu.addAction(tr("Apri terminale qui"), this, [this, baseDir] { emit openTerminalRequested(baseDir); });
    if (it) {
        menu.addSeparator();
        menu.addAction(tr("Rinomina (F2)"), this, &FileExplorer::promptRenameSelected);
        menu.addAction(tr("Elimina"), this, &FileExplorer::promptDeleteSelected);
    }
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void FileExplorer::collectExpanded(QTreeWidgetItem *item, QStringList &out) const
{
    if (item->data(0, kIsDirRole).toBool() && item->isExpanded()) {
        out << QDir(m_rootPath).relativeFilePath(item->data(0, kPathRole).toString());
        for (int i = 0; i < item->childCount(); ++i)
            collectExpanded(item->child(i), out);
    }
}

QStringList FileExplorer::expandedRelativePaths() const
{
    if (m_rootPath.isEmpty())
        return {};
    return QStringList(m_wantedExpanded.cbegin(), m_wantedExpanded.cend());
}

void FileExplorer::applyExpanded(QTreeWidgetItem *item, const QSet<QString> &wanted)
{
    if (!item->data(0, kIsDirRole).toBool())
        return;
    const QString rel = QDir(m_rootPath).relativeFilePath(item->data(0, kPathRole).toString());
    if (wanted.contains(rel)) {
        item->setExpanded(true);
        onItemExpanded(item);
        for (int i = 0; i < item->childCount(); ++i)
            applyExpanded(item->child(i), wanted);
    }
}

void FileExplorer::restoreExpandedPaths(const QStringList &relPaths)
{
    if (m_rootPath.isEmpty() || relPaths.isEmpty())
        return;
    for (const QString &r : relPaths)
        m_wantedExpanded.insert(r);
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        applyExpanded(m_tree->topLevelItem(i), m_wantedExpanded);
}
