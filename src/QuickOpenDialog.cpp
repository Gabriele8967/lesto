#include "QuickOpenDialog.h"

#include "FileExplorer.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QStandardPaths>
#include <QStringView>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <vector>

namespace {
constexpr int kMaxIndexedFiles = 200000;
constexpr int kDisplayLimit = 80;
} // namespace

QuickOpenDialog::QuickOpenDialog(QWidget *parent) : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint)
{
    resize(560, 400);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    m_input = new QLineEdit;
    m_input->setPlaceholderText(tr("Apri file per nome o frammenti di percorso…"));
    m_input->installEventFilter(this);
    layout->addWidget(m_input);

    m_list = new QListWidget;
    m_list->setUniformItemSizes(true);
    layout->addWidget(m_list, 1);

    m_status = new QLabel;
    layout->addWidget(m_status);

    m_updateTimer.setSingleShot(true);
    m_updateTimer.setInterval(30);
    connect(&m_updateTimer, &QTimer::timeout, this, &QuickOpenDialog::updateResults);

    connect(m_input, &QLineEdit::textChanged, this, [this] {
        m_updateTimer.stop();
        updateResults();
    });
    connect(m_list, &QListWidget::itemActivated, this, [this] { acceptCurrent(); });
    connect(m_list, &QListWidget::itemClicked, this, [this] { acceptCurrent(); });
}

QuickOpenDialog::~QuickOpenDialog()
{
    stopIndexing();
}

void QuickOpenDialog::openForProject(const QString &rootDir)
{
    stopIndexing();
    m_rootDir = QDir(rootDir).absolutePath();
    m_allFiles.clear();
    m_capped = false;
    m_selectedPath.clear();
    m_input->clear();
    m_list->clear();
    startIndexing();
    show();
    m_input->setFocus();
}

void QuickOpenDialog::stopIndexing()
{
    m_updateTimer.stop();
    m_indexing = false;
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
    if (m_rgProc) {
        QProcess *p = m_rgProc;
        m_rgProc = nullptr;
        p->disconnect(this);
        if (p->state() == QProcess::NotRunning) {
            p->deleteLater();
        } else {
            p->setParent(nullptr);
            connect(p, &QProcess::finished, p, &QObject::deleteLater);
            p->kill();
        }
    }
    m_rgBuffer.clear();
    if (m_rgBuffer.capacity() > 65536)
        m_rgBuffer.squeeze();
}

void QuickOpenDialog::releaseIndexMemory()
{
    m_allFiles.clear();
    m_allFiles.squeeze();
    m_rgBuffer.clear();
    m_rgBuffer.squeeze();
    if (m_list)
        m_list->clear();
}

void QuickOpenDialog::hideEvent(QHideEvent *e)
{
    QDialog::hideEvent(e);
    stopIndexing();
    releaseIndexMemory();
#ifdef __APPLE__
    // Su macOS la finestra principale resta inattiva dopo un popup e le scorciatoie non scattano.
    // Altrove ci pensa il gestore delle finestre: forzarlo toglierebbe il fuoco a un'altra applicazione.
    if (QWidget *p = parentWidget(); p && p->window()->isVisible())
        p->window()->activateWindow();
#endif
}

void QuickOpenDialog::startIndexing()
{
    if (m_rootDir.isEmpty())
        return;
    m_indexing = true;
    m_capped = false;
    m_status->setText(tr("Indicizzazione in corso…"));

    const QString rg = QStandardPaths::findExecutable(QStringLiteral("rg"));
    if (!rg.isEmpty()) {
        m_rgBuffer.clear();
        auto *proc = new QProcess(this);
        m_rgProc = proc;
        proc->setWorkingDirectory(m_rootDir);
        proc->setProgram(rg);
        proc->setArguments({QStringLiteral("--files"), QStringLiteral("--color=never")});
        connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc] {
            m_rgBuffer.append(proc->readAllStandardOutput());
            QStringList batch;
            int pos = 0;
            const int total = m_rgBuffer.size();
            const char *raw = m_rgBuffer.constData();
            while (pos < total) {
                const int nl = m_rgBuffer.indexOf('\n', pos);
                if (nl < 0)
                    break;
                int len = nl - pos;
                if (len > 0 && raw[pos + len - 1] == '\r')
                    --len;
                if (len > 0)
                    batch << QString::fromUtf8(raw + pos, len);
                pos = nl + 1;
            }
            if (pos >= total)
                m_rgBuffer.clear();
            else if (pos > 0)
                m_rgBuffer.remove(0, pos);
            if (!batch.isEmpty())
                appendFilesBatch(batch);
        });
        connect(proc, &QProcess::finished, this, [this, proc] {
            const QByteArray tail = m_rgBuffer.trimmed();
            m_rgBuffer.clear();
            if (m_rgBuffer.capacity() > 65536)
                m_rgBuffer.squeeze();
            if (!tail.isEmpty() && !m_capped)
                appendFilesBatch({QString::fromUtf8(tail)});
            m_indexing = false;
            proc->deleteLater();
            if (m_rgProc == proc)
                m_rgProc = nullptr;
            m_updateTimer.stop();
            updateResults();
        });
        proc->start();
        return;
    }

    // Fallback asincrono senza ripgrep
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_cancelFlag = cancel;
    const QString root = m_rootDir;
    const QString rootPrefix = root.endsWith('/') ? root : (root + '/');
    QPointer<QuickOpenDialog> self(this);
    (void)QtConcurrent::run([self, root, rootPrefix, cancel] {
        QStringList pending{root};
        QStringList batch;
        batch.reserve(256);
        int sentTotal = 0;
        while (!pending.isEmpty() && !cancel->load(std::memory_order_relaxed) && sentTotal < kMaxIndexedFiles) {
            const QString dir = pending.takeFirst();
            QDirIterator di(dir, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
            while (di.hasNext() && !cancel->load(std::memory_order_relaxed) && sentTotal < kMaxIndexedFiles) {
                di.next();
                const QFileInfo fi = di.fileInfo();
                if (fi.isDir()) {
                    if (!FileExplorer::isExcludedDirName(fi.fileName()))
                        pending << fi.absoluteFilePath();
                    continue;
                }
                const QString abs = fi.absoluteFilePath();
                batch << (abs.startsWith(rootPrefix) ? abs.mid(rootPrefix.size()) : QDir(root).relativeFilePath(abs));
                ++sentTotal;
                if (batch.size() >= 256) {
                    QStringList send = std::move(batch);
                    batch.clear();
                    batch.reserve(256);
                    QMetaObject::invokeMethod(self, [self, cancel, send = std::move(send)] {
                        if (self && !cancel->load(std::memory_order_relaxed))
                            self->appendFilesBatch(send);
                    }, Qt::QueuedConnection);
                }
            }
        }
        QMetaObject::invokeMethod(self, [self, cancel, batch = std::move(batch)] {
            if (!self || cancel->load(std::memory_order_relaxed))
                return;
            if (!batch.isEmpty())
                self->appendFilesBatch(batch);
            self->m_indexing = false;
            self->m_updateTimer.stop();
            self->updateResults();
        }, Qt::QueuedConnection);
    });
}

void QuickOpenDialog::appendFilesBatch(const QStringList &relPaths)
{
    if (m_capped)
        return;
    const int remaining = kMaxIndexedFiles - int(m_allFiles.size());
    if (remaining <= 0) {
        m_capped = true;
        stopIndexing();
        updateResults();
        return;
    }
    const int take = qMin<int>(int(relPaths.size()), remaining);
    m_allFiles.reserve(m_allFiles.size() + take);
    for (int i = 0; i < take; ++i) {
        const QString &rel = relPaths.at(i);
        const int slash = rel.lastIndexOf(QLatin1Char('/'));
        FileEntry e;
        e.relPath = rel;
        e.lowerPath = rel.toLower();
        e.fileNamePos = (slash >= 0) ? (slash + 1) : 0;
        m_allFiles.push_back(std::move(e));
    }
    if (m_allFiles.size() >= kMaxIndexedFiles) {
        m_capped = true;
        stopIndexing();
        updateResults();
        return;
    }
    // Mostra subito il primissimo lotto, poi coalescing a 30 ms per evitare ri-ordinamenti O(N^2) in streaming.
    if (m_list->count() == 0) {
        m_updateTimer.stop();
        updateResults();
    } else if (!m_updateTimer.isActive()) {
        m_updateTimer.start();
    }
}

int QuickOpenDialog::matchEntryScore(const FileEntry &entry, const QString &lowQuery, const QStringList &tokens)
{
    if (lowQuery.isEmpty())
        return 1;

    const QStringView lowPath(entry.lowerPath);
    const QStringView baseName = lowPath.sliced(qMin<qsizetype>(entry.fileNamePos, lowPath.size()));

    if (tokens.size() > 1) {
        int score = 0;
        for (const QString &tok : tokens) {
            const qsizetype idx = lowPath.indexOf(tok);
            if (idx < 0)
                return -1;
            score += baseName.contains(tok) ? 100 : 30;
        }
        return score - int(entry.relPath.size()) / 4;
    }

    if (baseName == lowQuery)
        return 1000;
    if (baseName.startsWith(lowQuery))
        return 800 - int(baseName.size());
    const qsizetype baseIdx = baseName.indexOf(lowQuery);
    if (baseIdx >= 0)
        return 600 - int(baseIdx);
    const qsizetype pathIdx = lowPath.indexOf(lowQuery);
    if (pathIdx >= 0)
        return 400 - int(pathIdx);

    // Sottosequenza ordinata (fuzzy)
    qsizetype qi = 0;
    int bonus = 0;
    qsizetype lastMatch = -2;
    const qsizetype pLen = lowPath.size();
    const qsizetype qLen = lowQuery.size();
    for (qsizetype i = 0; i < pLen && qi < qLen; ++i) {
        if (lowPath.at(i) == lowQuery.at(qi)) {
            if (i == lastMatch + 1)
                bonus += 10;
            if (i == 0 || lowPath.at(i - 1) == QLatin1Char('/') || lowPath.at(i - 1) == QLatin1Char('_') ||
                lowPath.at(i - 1) == QLatin1Char('-'))
                bonus += 15;
            lastMatch = i;
            ++qi;
        }
    }
    if (qi == qLen)
        return 100 + bonus - int(entry.relPath.size());
    return -1;
}

int QuickOpenDialog::matchScore(const QString &relPath, const QString &query)
{
    const QString lowQuery = query.trimmed().toLower();
    if (lowQuery.isEmpty())
        return 1;
    FileEntry e;
    e.relPath = relPath;
    e.lowerPath = relPath.toLower();
    const int slash = relPath.lastIndexOf(QLatin1Char('/'));
    e.fileNamePos = (slash >= 0) ? (slash + 1) : 0;
    const QStringList tokens = lowQuery.contains(QLatin1Char(' '))
                                   ? lowQuery.split(QLatin1Char(' '), Qt::SkipEmptyParts)
                                   : QStringList{};
    return matchEntryScore(e, lowQuery, tokens);
}

void QuickOpenDialog::updateResults()
{
    const QString lowQuery = m_input->text().trimmed().toLower();
    const int total = int(m_allFiles.size());

    int found = 0;
    std::vector<int> topIndices;
    if (lowQuery.isEmpty()) {
        found = total;
        const int limit = qMin(total, kDisplayLimit);
        topIndices.reserve(limit);
        for (int i = 0; i < limit; ++i)
            topIndices.push_back(i);
    } else {
        const QStringList tokens = lowQuery.contains(QLatin1Char(' '))
                                       ? lowQuery.split(QLatin1Char(' '), Qt::SkipEmptyParts)
                                       : QStringList{};
        struct ScoredIdx {
            int idx;
            int score;
        };
        std::vector<ScoredIdx> matches;
        matches.reserve(qMin(total, 1024));
        for (int i = 0; i < total; ++i) {
            const int s = matchEntryScore(m_allFiles.at(i), lowQuery, tokens);
            if (s >= 0)
                matches.push_back({i, s});
        }
        found = int(matches.size());
        const int limit = qMin(found, kDisplayLimit);
        if (limit > 0) {
            std::partial_sort(matches.begin(), matches.begin() + limit, matches.end(),
                              [](const ScoredIdx &a, const ScoredIdx &b) {
                                  return (a.score != b.score) ? (a.score > b.score) : (a.idx < b.idx);
                              });
            topIndices.reserve(limit);
            for (int i = 0; i < limit; ++i)
                topIndices.push_back(matches[i].idx);
        }
    }

    m_list->setUpdatesEnabled(false);
    m_list->clear();
    for (int idx : topIndices) {
        const FileEntry &e = m_allFiles.at(idx);
        const QString &rel = e.relPath;
        QString display;
        if (e.fileNamePos <= 0) {
            display = rel;
        } else {
            display = rel.mid(e.fileNamePos) + QStringLiteral("   ") + rel.left(e.fileNamePos - 1);
        }
        auto *it = new QListWidgetItem(display);
        it->setData(Qt::UserRole, rel);
        m_list->addItem(it);
    }
    if (m_list->count() > 0)
        m_list->setCurrentRow(0);
    m_list->setUpdatesEnabled(true);

    const QString foundStr = (found == 1) ? tr("1 file trovato") : tr("%1 file trovati").arg(found);
    if (m_indexing)
        m_status->setText(tr("%1 (indicizzazione in corso…)").arg(foundStr));
    else if (m_capped)
        m_status->setText(tr("%1 su %2 (limite raggiunto)").arg(foundStr).arg(total));
    else
        m_status->setText(tr("%1 su %2").arg(foundStr).arg(total));
}

void QuickOpenDialog::acceptCurrent()
{
    QListWidgetItem *it = m_list->currentItem();
    if (!it)
        return;
    const QString rel = it->data(Qt::UserRole).toString();
    m_selectedPath = QDir(m_rootDir).filePath(rel);
    stopIndexing();
    emit fileChosen(m_selectedPath);
    accept();
}

bool QuickOpenDialog::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_input && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Down) {
            if (m_list->count() > 0)
                m_list->setCurrentRow((m_list->currentRow() + 1) % m_list->count());
            return true;
        }
        if (ke->key() == Qt::Key_Up) {
            if (m_list->count() > 0)
                m_list->setCurrentRow((m_list->currentRow() - 1 + m_list->count()) % m_list->count());
            return true;
        }
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            acceptCurrent();
            return true;
        }
        if (ke->key() == Qt::Key_Escape) {
            stopIndexing();
            reject();
            return true;
        }
    }
    return QDialog::eventFilter(obj, e);
}
