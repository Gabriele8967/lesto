#include "QuickOpenDialog.h"

#include "FileExplorer.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <memory>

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

    connect(m_input, &QLineEdit::textChanged, this, &QuickOpenDialog::updateResults);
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
    m_selectedPath.clear();
    m_input->clear();
    m_list->clear();
    startIndexing();
    show();
    m_input->setFocus();
}

void QuickOpenDialog::stopIndexing()
{
    m_indexing = false;
    if (m_cancelFlag)
        m_cancelFlag->store(true);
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
}

void QuickOpenDialog::startIndexing()
{
    if (m_rootDir.isEmpty())
        return;
    m_indexing = true;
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
            int nl = 0;
            while ((nl = m_rgBuffer.indexOf('\n')) >= 0) {
                QByteArray line = m_rgBuffer.left(nl);
                m_rgBuffer.remove(0, nl + 1);
                if (!line.isEmpty() && line.endsWith('\r'))
                    line.chop(1);
                if (!line.isEmpty())
                    batch << QString::fromUtf8(line);
            }
            if (!batch.isEmpty())
                appendFilesBatch(batch);
        });
        connect(proc, &QProcess::finished, this, [this, proc] {
            if (!m_rgBuffer.isEmpty()) {
                appendFilesBatch({QString::fromUtf8(m_rgBuffer.trimmed())});
                m_rgBuffer.clear();
            }
            m_indexing = false;
            proc->deleteLater();
            if (m_rgProc == proc)
                m_rgProc = nullptr;
            updateResults();
        });
        proc->start();
        return;
    }

    // Fallback asincrono senza ripgrep
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_cancelFlag = cancel;
    const QString root = m_rootDir;
    QPointer<QuickOpenDialog> self(this);
    (void)QtConcurrent::run([self, root, cancel] {
        QStringList pending{root};
        QStringList batch;
        while (!pending.isEmpty() && !cancel->load()) {
            const QString dir = pending.takeFirst();
            QDirIterator di(dir, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
            while (di.hasNext() && !cancel->load()) {
                di.next();
                const QFileInfo fi = di.fileInfo();
                if (fi.isDir()) {
                    if (!FileExplorer::isExcludedDirName(fi.fileName()))
                        pending << fi.absoluteFilePath();
                    continue;
                }
                batch << QDir(root).relativeFilePath(fi.absoluteFilePath());
                if (batch.size() >= 100) {
                    QStringList send = std::move(batch);
                    batch.clear();
                    QMetaObject::invokeMethod(self, [self, send] {
                        if (self)
                            self->appendFilesBatch(send);
                    }, Qt::QueuedConnection);
                }
            }
        }
        QMetaObject::invokeMethod(self, [self, batch] {
            if (!self)
                return;
            if (!batch.isEmpty())
                self->appendFilesBatch(batch);
            self->m_indexing = false;
            self->updateResults();
        }, Qt::QueuedConnection);
    });
}

void QuickOpenDialog::appendFilesBatch(const QStringList &relPaths)
{
    m_allFiles.append(relPaths);
    updateResults();
}

int QuickOpenDialog::matchScore(const QString &relPath, const QString &query)
{
    const QString q = query.trimmed();
    if (q.isEmpty())
        return 1;
    const QString lowPath = relPath.toLower();
    const QString lowQuery = q.toLower();
    const QString baseName = QFileInfo(relPath).fileName().toLower();

    // Frammenti separati da spazio: tutti devono apparire nel percorso
    const QStringList tokens = lowQuery.split(' ', Qt::SkipEmptyParts);
    if (tokens.size() > 1) {
        int score = 0;
        for (const QString &tok : tokens) {
            const int idx = lowPath.indexOf(tok);
            if (idx < 0)
                return -1;
            score += baseName.contains(tok) ? 100 : 30;
        }
        return score - relPath.size() / 4;
    }

    if (baseName == lowQuery)
        return 1000;
    if (baseName.startsWith(lowQuery))
        return 800 - baseName.size();
    if (baseName.contains(lowQuery))
        return 600 - baseName.indexOf(lowQuery);
    if (lowPath.contains(lowQuery))
        return 400 - lowPath.indexOf(lowQuery);

    // Sottosequenza ordinata (fuzzy)
    int qi = 0;
    int bonus = 0;
    int lastMatch = -2;
    for (int i = 0; i < lowPath.size() && qi < lowQuery.size(); ++i) {
        if (lowPath.at(i) == lowQuery.at(qi)) {
            if (i == lastMatch + 1)
                bonus += 10;
            if (i == 0 || lowPath.at(i - 1) == '/' || lowPath.at(i - 1) == '_' || lowPath.at(i - 1) == '-')
                bonus += 15;
            lastMatch = i;
            ++qi;
        }
    }
    if (qi == lowQuery.size())
        return 100 + bonus - relPath.size();
    return -1;
}

void QuickOpenDialog::updateResults()
{
    const QString q = m_input->text();
    struct Scored {
        QString path;
        int score;
    };
    std::vector<Scored> matches;
    matches.reserve(qMin(m_allFiles.size(), 500));

    for (const QString &f : m_allFiles) {
        const int s = matchScore(f, q);
        if (s >= 0)
            matches.push_back({f, s});
    }
    std::stable_sort(matches.begin(), matches.end(), [](const Scored &a, const Scored &b) {
        return a.score > b.score;
    });

    const int limit = qMin<int>(int(matches.size()), 80);
    m_list->setUpdatesEnabled(false);
    m_list->clear();
    for (int i = 0; i < limit; ++i) {
        const QString &rel = matches[i].path;
        const QFileInfo fi(rel);
        const QString dir = fi.path();
        const QString display = (dir == QLatin1String(".")) ? fi.fileName() : (fi.fileName() + QStringLiteral("   ") + dir);
        auto *it = new QListWidgetItem(display);
        it->setData(Qt::UserRole, rel);
        m_list->addItem(it);
    }
    if (m_list->count() > 0)
        m_list->setCurrentRow(0);
    m_list->setUpdatesEnabled(true);

    const int found = int(matches.size());
    const QString foundStr = (found == 1) ? tr("1 file trovato") : tr("%1 file trovati").arg(found);
    m_status->setText(m_indexing ? tr("%1 (indicizzazione in corso…)").arg(foundStr)
                                 : tr("%1 su %2").arg(foundStr).arg(m_allFiles.size()));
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
