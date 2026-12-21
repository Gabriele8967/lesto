#include "SearchPanel.h"

#include "FileExplorer.h"

#include <QCheckBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMutex>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWaitCondition>
#include <QtConcurrent/QtConcurrentRun>

#include <cstring>
#include <thread>
#include <vector>

namespace {
constexpr int kFilePathRole = Qt::UserRole + 1;
constexpr int kLineRole = Qt::UserRole + 2;
constexpr int kColRole = Qt::UserRole + 3;
constexpr int kMaxMatches = 2000;

inline unsigned char asciiLower(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

int findLiteralBytes(const char *hay, int hayLen, const char *needle, int needleLen, int from, bool caseSens)
{
    if (needleLen <= 0 || from < 0 || from + needleLen > hayLen)
        return -1;
    if (caseSens) {
        const void *hit = ::memmem(hay + from, size_t(hayLen - from), needle, size_t(needleLen));
        return hit ? int(static_cast<const char *>(hit) - hay) : -1;
    }
    const unsigned char firstLow = asciiLower(static_cast<unsigned char>(needle[0]));
    const int limit = hayLen - needleLen;
    for (int i = from; i <= limit; ++i) {
        if (asciiLower(static_cast<unsigned char>(hay[i])) != firstLow)
            continue;
        int j = 1;
        while (j < needleLen &&
               asciiLower(static_cast<unsigned char>(hay[i + j])) == static_cast<unsigned char>(needle[j]))
            ++j;
        if (j == needleLen)
            return i;
    }
    return -1;
}
} // namespace

SearchPanel::SearchPanel(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *header = new QWidget;
    auto *hl = new QVBoxLayout(header);
    hl->setContentsMargins(8, 6, 8, 6);
    hl->setSpacing(4);

    auto *titleRow = new QHBoxLayout;
    auto *title = new QLabel(tr("RICERCA"));
    title->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 11px;"));
    titleRow->addWidget(title, 1);
    m_stopBtn = new QToolButton;
    m_stopBtn->setText(tr("Ferma"));
    m_stopBtn->hide();
    connect(m_stopBtn, &QToolButton::clicked, this, &SearchPanel::cancelSearch);
    titleRow->addWidget(m_stopBtn);
    hl->addLayout(titleRow);

    m_queryEdit = new QLineEdit;
    m_queryEdit->setPlaceholderText(tr("Cerca nel progetto…"));
    hl->addWidget(m_queryEdit);

    auto *opts = new QHBoxLayout;
    opts->setSpacing(6);
    m_caseBox = new QCheckBox(tr("Aa"));
    m_caseBox->setToolTip(tr("Maiuscole/minuscole"));
    m_wordBox = new QCheckBox(tr("Parola"));
    m_wordBox->setToolTip(tr("Parola intera"));
    m_regexBox = new QCheckBox(tr("Regex"));
    m_regexBox->setToolTip(tr("Espressione regolare"));
    opts->addWidget(m_caseBox);
    opts->addWidget(m_wordBox);
    opts->addWidget(m_regexBox);
    opts->addStretch();
    hl->addLayout(opts);

    m_statusLabel = new QLabel;
    hl->addWidget(m_statusLabel);
    layout->addWidget(header);

    m_tree = new QTreeWidget;
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setIndentation(14);
    layout->addWidget(m_tree, 1);

    m_debounce.setSingleShot(true);
    m_debounce.setInterval(180);
    connect(&m_debounce, &QTimer::timeout, this, [this] { startSearch(m_queryEdit->text()); });

    connect(m_queryEdit, &QLineEdit::textChanged, this, [this] { m_debounce.start(); });
    connect(m_queryEdit, &QLineEdit::returnPressed, this, [this] {
        m_debounce.stop();
        startSearch(m_queryEdit->text());
    });
    connect(m_caseBox, &QCheckBox::toggled, this, [this] { startSearch(m_queryEdit->text()); });
    connect(m_wordBox, &QCheckBox::toggled, this, [this] { startSearch(m_queryEdit->text()); });
    connect(m_regexBox, &QCheckBox::toggled, this, [this] { startSearch(m_queryEdit->text()); });

    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *it, int) {
        if (!it || it->parent() == nullptr)
            return;
        const QString p = it->data(0, kFilePathRole).toString();
        const int line = it->data(0, kLineRole).toInt();
        const int col = it->data(0, kColRole).toInt();
        if (!p.isEmpty() && line > 0)
            emit matchActivated(p, line, qMax(0, col - 1));
    });
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it, int) {
        if (!it || it->parent() == nullptr)
            return;
        const QString p = it->data(0, kFilePathRole).toString();
        const int line = it->data(0, kLineRole).toInt();
        const int col = it->data(0, kColRole).toInt();
        if (!p.isEmpty() && line > 0)
            emit matchActivated(p, line, qMax(0, col - 1));
    });
}

SearchPanel::~SearchPanel()
{
    cancelSearch();
}

void SearchPanel::setRootPath(const QString &dirPath)
{
    cancelSearch();
    m_rootPath = dirPath.isEmpty() ? QString() : QDir(dirPath).absolutePath();
    m_tree->clear();
    m_fileItems.clear();
    m_totalMatches = 0;
    m_statusLabel->clear();
}

void SearchPanel::focusSearchInput(const QString &initialQuery)
{
    if (!initialQuery.isEmpty())
        m_queryEdit->setText(initialQuery);
    m_queryEdit->setFocus();
    m_queryEdit->selectAll();
}

void SearchPanel::cancelSearch()
{
    m_debounce.stop();
    m_searching = false;
    m_stopBtn->hide();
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
    m_rgBuf.clear();
    if (m_rgBuf.capacity() > 65536)
        m_rgBuf.squeeze();
}

void SearchPanel::startSearch(const QString &query)
{
    cancelSearch();
    m_tree->clear();
    m_fileItems.clear();
    m_totalMatches = 0;
    m_rgBuf.clear();

    const QString q = query;
    if (q.isEmpty() || m_rootPath.isEmpty()) {
        m_statusLabel->clear();
        return;
    }

    m_searching = true;
    m_stopBtn->show();
    m_statusLabel->setText(tr("Ricerca in corso…"));

    const QString rg = QStandardPaths::findExecutable(QStringLiteral("rg"));
    if (!rg.isEmpty()) {
        auto *proc = new QProcess(this);
        m_rgProc = proc;
        proc->setWorkingDirectory(m_rootPath);
        proc->setProgram(rg);
        QStringList args{QStringLiteral("--vimgrep"), QStringLiteral("--color=never"), QStringLiteral("--no-heading"),
                         QStringLiteral("--max-filesize=2M")};
        if (!m_caseBox->isChecked())
            args << QStringLiteral("-i");
        if (m_wordBox->isChecked())
            args << QStringLiteral("-w");
        if (!m_regexBox->isChecked())
            args << QStringLiteral("-F");
        args << QStringLiteral("--") << q << QStringLiteral(".");
        proc->setArguments(args);

        auto parseLines = [this](const QByteArray &chunk, bool flushAll) {
            m_rgBuf.append(chunk);
            QVector<SearchMatch> batch;
            const int total = m_rgBuf.size();
            const char *buf = m_rgBuf.constData();
            int pos = 0;
            while (pos < total) {
                const int nl = m_rgBuf.indexOf('\n', pos);
                if (nl < 0 && !flushAll)
                    break;
                int len = (nl >= 0 ? nl : total) - pos;
                if (len > 0 && buf[pos + len - 1] == '\r')
                    --len;
                if (len > 0) {
                    const QString line = QString::fromUtf8(buf + pos, len);
                    // Formato --vimgrep: file:line:col:text
                    const int c1 = line.indexOf(':');
                    const int c2 = c1 > 0 ? line.indexOf(':', c1 + 1) : -1;
                    const int c3 = c2 > 0 ? line.indexOf(':', c2 + 1) : -1;
                    if (c1 > 0 && c2 > c1 && c3 > c2) {
                        SearchMatch sm;
                        sm.relPath = line.left(c1);
                        if (sm.relPath.startsWith(QLatin1String("./")))
                            sm.relPath = sm.relPath.mid(2);
                        sm.line = line.mid(c1 + 1, c2 - c1 - 1).toInt();
                        sm.col = line.mid(c2 + 1, c3 - c2 - 1).toInt();
                        sm.preview = line.mid(c3 + 1).trimmed().left(200);
                        batch.push_back(std::move(sm));
                    }
                }
                if (nl < 0) {
                    pos = total;
                    break;
                }
                pos = nl + 1;
            }
            if (pos >= total)
                m_rgBuf.clear();
            else if (pos > 0)
                m_rgBuf.remove(0, pos);
            if (!batch.isEmpty())
                appendMatches(batch);
        };

        connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc, parseLines] {
            parseLines(proc->readAllStandardOutput(), false);
            if (m_totalMatches >= kMaxMatches) {
                cancelSearch();
                m_statusLabel->setText(m_totalMatches == 1
                                           ? tr("1 risultato (limite raggiunto)")
                                           : tr("%1 risultati (limite raggiunto)").arg(m_totalMatches));
                emit searchFinished(m_totalMatches);
            }
        });
        connect(proc, &QProcess::finished, this, [this, proc, parseLines] {
            parseLines(proc->readAllStandardOutput(), true);
            if (m_rgBuf.capacity() > 65536)
                m_rgBuf.squeeze();
            m_searching = false;
            m_stopBtn->hide();
            const QString resStr = (m_totalMatches == 1) ? tr("1 risultato") : tr("%1 risultati").arg(m_totalMatches);
            m_statusLabel->setText(tr("%1 in %2 file").arg(resStr).arg(m_fileItems.size()));
            proc->deleteLater();
            if (m_rgProc == proc)
                m_rgProc = nullptr;
            emit searchFinished(m_totalMatches);
        });
        proc->start();
        return;
    }

    // Fallback asincrono C++ parallelo senza ripgrep (pre-filtro raw-byte + pool multi-thread)
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_cancelFlag = cancel;
    const QString root = m_rootPath;
    const QString rootPrefix = root.endsWith('/') ? root : (root + '/');
    const bool caseSens = m_caseBox->isChecked();
    const bool useRegex = m_regexBox->isChecked();
    const bool wholeWord = m_wordBox->isChecked();
    QPointer<SearchPanel> self(this);

    (void)QtConcurrent::run([self, root, rootPrefix, q, caseSens, useRegex, wholeWord, cancel] {
        QString pattern = useRegex ? q : QRegularExpression::escape(q);
        if (wholeWord)
            pattern = QStringLiteral("\\b") + pattern + QStringLiteral("\\b");
        const QRegularExpression::PatternOptions opts =
            caseSens ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption;
        const QRegularExpression reTest(pattern, opts);
        if (!reTest.isValid()) {
            QMetaObject::invokeMethod(self, [self] {
                if (self) {
                    self->m_searching = false;
                    self->m_stopBtn->hide();
                    self->m_statusLabel->setText(tr("Espressione regolare non valida."));
                    emit self->searchFinished(0);
                }
            }, Qt::QueuedConnection);
            return;
        }

        // Pre-filtro velocissimo sui byte grezzi per ricerche letterali (evita decode UTF-16 e split sui file senza match)
        const QByteArray rawNeedle = (!useRegex) ? (caseSens ? q.toUtf8() : q.toLower().toUtf8()) : QByteArray{};
        bool asciiNeedle = !rawNeedle.isEmpty();
        if (!caseSens) {
            for (unsigned char ch : rawNeedle) {
                if (ch >= 0x80) {
                    asciiNeedle = false;
                    break;
                }
            }
        }
        const bool canBytePrefilter = !rawNeedle.isEmpty() && (caseSens || asciiNeedle);

        QMutex queueMutex;
        QWaitCondition queueCv;
        QStringList dirQueue{root};
        int activeWorkers = 0;
        std::atomic<int> totalFound{0};

        const int workerCount = qBound(2, QThread::idealThreadCount(), 8);
        std::vector<std::thread> workers;
        workers.reserve(workerCount);

        auto workerFn = [&] {
            const QRegularExpression localRe(pattern, opts);
            QVector<SearchMatch> batch;
            batch.reserve(40);
            auto flushBatch = [&] {
                if (batch.isEmpty())
                    return;
                QVector<SearchMatch> send = std::move(batch);
                batch.clear();
                batch.reserve(40);
                QMetaObject::invokeMethod(self, [self, cancel, send = std::move(send)] {
                    if (self && self->m_searching && !cancel->load(std::memory_order_relaxed))
                        self->appendMatches(send);
                }, Qt::QueuedConnection);
            };

            for (;;) {
                QString dir;
                {
                    QMutexLocker lk(&queueMutex);
                    while (dirQueue.isEmpty() && activeWorkers > 0 &&
                           !cancel->load(std::memory_order_relaxed) &&
                           totalFound.load(std::memory_order_relaxed) < kMaxMatches) {
                        queueCv.wait(&queueMutex, 20);
                    }
                    if (cancel->load(std::memory_order_relaxed) ||
                        totalFound.load(std::memory_order_relaxed) >= kMaxMatches ||
                        dirQueue.isEmpty()) {
                        queueCv.wakeAll();
                        break;
                    }
                    dir = dirQueue.takeLast();
                    ++activeWorkers;
                }

                QStringList subdirs;
                QDirIterator di(dir, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
                while (di.hasNext() && !cancel->load(std::memory_order_relaxed) &&
                       totalFound.load(std::memory_order_relaxed) < kMaxMatches) {
                    di.next();
                    const QFileInfo fi = di.fileInfo();
                    if (fi.isDir()) {
                        if (!FileExplorer::isExcludedDirName(fi.fileName()))
                            subdirs << fi.absoluteFilePath();
                        continue;
                    }
                    if (fi.size() <= 0 || fi.size() > 2 * 1024 * 1024)
                        continue;
                    QFile f(fi.absoluteFilePath());
                    if (!f.open(QIODevice::ReadOnly))
                        continue;
                    const QByteArray bytes = f.readAll();
                    const int bLen = bytes.size();
                    const char *bData = bytes.constData();
                    if (std::memchr(bData, '\0', size_t(qMin(bLen, 8192))) != nullptr)
                        continue; // binario

                    if (canBytePrefilter) {
                        int hitPos = findLiteralBytes(bData, bLen, rawNeedle.constData(), rawNeedle.size(), 0, caseSens);
                        if (hitPos < 0)
                            continue;
                        const QString abs = fi.absoluteFilePath();
                        const QString rel = abs.startsWith(rootPrefix) ? abs.mid(rootPrefix.size())
                                                                       : QDir(root).relativeFilePath(abs);
                        int lineNum = 1;
                        int countedUpTo = 0;
                        while (hitPos >= 0 && totalFound.load(std::memory_order_relaxed) < kMaxMatches &&
                               !cancel->load(std::memory_order_relaxed)) {
                            // Trova i confini della riga contenente hitPos
                            int lineStart = hitPos;
                            while (lineStart > 0 && bData[lineStart - 1] != '\n')
                                --lineStart;
                            int lineEnd = hitPos;
                            while (lineEnd < bLen && bData[lineEnd] != '\n')
                                ++lineEnd;
                            for (int k = countedUpTo; k < lineStart; ++k)
                                if (bData[k] == '\n')
                                    ++lineNum;
                            countedUpTo = lineStart;

                            int cleanEnd = lineEnd;
                            if (cleanEnd > lineStart && bData[cleanEnd - 1] == '\r')
                                --cleanEnd;
                            const QString lineStr = QString::fromUtf8(bData + lineStart, cleanEnd - lineStart);
                            int col1 = 1;
                            bool matched = true;
                            if (wholeWord) {
                                const auto m = localRe.match(lineStr);
                                matched = m.hasMatch();
                                if (matched)
                                    col1 = int(m.capturedStart(0)) + 1;
                            } else {
                                col1 = QString::fromUtf8(bData + lineStart, hitPos - lineStart).size() + 1;
                            }
                            if (matched) {
                                if (totalFound.fetch_add(1, std::memory_order_relaxed) < kMaxMatches) {
                                    batch.push_back({rel, lineNum, col1, lineStr.trimmed().left(200)});
                                    if (batch.size() >= 40)
                                        flushBatch();
                                } else {
                                    break;
                                }
                            }
                            if (lineEnd >= bLen)
                                break;
                            hitPos = findLiteralBytes(bData, bLen, rawNeedle.constData(), rawNeedle.size(),
                                                      lineEnd + 1, caseSens);
                        }
                        continue;
                    }

                    // Percorso regex o letterale Unicode case-insensitive: scansione righe senza QStringList
                    const QString abs = fi.absoluteFilePath();
                    const QString rel = abs.startsWith(rootPrefix) ? abs.mid(rootPrefix.size())
                                                                   : QDir(root).relativeFilePath(abs);
                    int lineStart = 0;
                    int lineNum = 1;
                    while (lineStart <= bLen && totalFound.load(std::memory_order_relaxed) < kMaxMatches &&
                           !cancel->load(std::memory_order_relaxed)) {
                        const void *nlPtr = std::memchr(bData + lineStart, '\n', size_t(bLen - lineStart));
                        const int lineEnd = nlPtr ? int(static_cast<const char *>(nlPtr) - bData) : bLen;
                        int cleanEnd = lineEnd;
                        if (cleanEnd > lineStart && bData[cleanEnd - 1] == '\r')
                            --cleanEnd;
                        if (cleanEnd > lineStart) {
                            const QString lineStr = QString::fromUtf8(bData + lineStart, cleanEnd - lineStart);
                            const auto m = localRe.match(lineStr);
                            if (m.hasMatch()) {
                                if (totalFound.fetch_add(1, std::memory_order_relaxed) < kMaxMatches) {
                                    batch.push_back({rel, lineNum, int(m.capturedStart(0)) + 1, lineStr.trimmed().left(200)});
                                    if (batch.size() >= 40)
                                        flushBatch();
                                } else {
                                    break;
                                }
                            }
                        }
                        if (!nlPtr)
                            break;
                        lineStart = lineEnd + 1;
                        ++lineNum;
                    }
                }

                {
                    QMutexLocker lk(&queueMutex);
                    if (!subdirs.isEmpty() && !cancel->load(std::memory_order_relaxed) &&
                        totalFound.load(std::memory_order_relaxed) < kMaxMatches) {
                        dirQueue.append(subdirs);
                    }
                    --activeWorkers;
                    queueCv.wakeAll();
                }
            }
            flushBatch();
        };

        for (int w = 0; w < workerCount; ++w)
            workers.emplace_back(workerFn);
        for (auto &t : workers)
            t.join();

        QMetaObject::invokeMethod(self, [self, cancel] {
            if (!self || cancel->load(std::memory_order_relaxed))
                return;
            self->m_searching = false;
            self->m_stopBtn->hide();
            const QString resStr = (self->m_totalMatches == 1) ? tr("1 risultato") : tr("%1 risultati").arg(self->m_totalMatches);
            self->m_statusLabel->setText(tr("%1 in %2 file").arg(resStr).arg(self->m_fileItems.size()));
            emit self->searchFinished(self->m_totalMatches);
        }, Qt::QueuedConnection);
    });
}

QTreeWidgetItem *SearchPanel::fileGroupItem(const QString &relPath)
{
    if (auto *existing = m_fileItems.value(relPath))
        return existing;
    auto *group = new QTreeWidgetItem(m_tree);
    group->setText(0, relPath);
    QFont f = group->font(0);
    f.setBold(true);
    group->setFont(0, f);
    group->setExpanded(true);
    m_fileItems.insert(relPath, group);
    return group;
}

void SearchPanel::appendMatches(const QVector<SearchMatch> &matches)
{
    m_tree->setUpdatesEnabled(false);
    for (const SearchMatch &m : matches) {
        if (m_totalMatches >= kMaxMatches)
            break;
        QTreeWidgetItem *group = fileGroupItem(m.relPath);
        auto *child = new QTreeWidgetItem(group);
        child->setText(0, QStringLiteral("%1: %2").arg(m.line).arg(m.preview));
        child->setData(0, kFilePathRole, QDir(m_rootPath).filePath(m.relPath));
        child->setData(0, kLineRole, m.line);
        child->setData(0, kColRole, m.col);
        ++m_totalMatches;
    }
    m_tree->setUpdatesEnabled(true);
    const QString resStr = (m_totalMatches == 1) ? tr("1 risultato") : tr("%1 risultati").arg(m_totalMatches);
    m_statusLabel->setText(m_searching ? tr("%1 trovato…").arg(resStr)
                                       : tr("%1 in %2 file").arg(resStr).arg(m_fileItems.size()));
}
