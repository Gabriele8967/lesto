#include "SearchPanel.h"

#include "FileExplorer.h"

#include <QCheckBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace {
constexpr int kFilePathRole = Qt::UserRole + 1;
constexpr int kLineRole = Qt::UserRole + 2;
constexpr int kColRole = Qt::UserRole + 3;
constexpr int kMaxMatches = 2000;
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
            for (;;) {
                const int nl = m_rgBuf.indexOf('\n');
                if (nl < 0 && !flushAll)
                    break;
                QByteArray raw = (nl >= 0) ? m_rgBuf.left(nl) : m_rgBuf;
                if (nl >= 0)
                    m_rgBuf.remove(0, nl + 1);
                else
                    m_rgBuf.clear();
                if (raw.endsWith('\r'))
                    raw.chop(1);
                if (raw.isEmpty()) {
                    if (nl < 0)
                        break;
                    continue;
                }
                const QString line = QString::fromUtf8(raw);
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
                    batch.push_back(sm);
                }
                if (nl < 0)
                    break;
            }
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

    // Fallback asincrono C++ senza ripgrep
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_cancelFlag = cancel;
    const QString root = m_rootPath;
    const bool caseSens = m_caseBox->isChecked();
    const bool useRegex = m_regexBox->isChecked();
    const bool wholeWord = m_wordBox->isChecked();
    QPointer<SearchPanel> self(this);

    (void)QtConcurrent::run([self, root, q, caseSens, useRegex, wholeWord, cancel] {
        QString pattern = useRegex ? q : QRegularExpression::escape(q);
        if (wholeWord)
            pattern = QStringLiteral("\\b") + pattern + QStringLiteral("\\b");
        QRegularExpression re(pattern, caseSens ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
        if (!re.isValid()) {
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

        int found = 0;
        QStringList pending{root};
        QVector<SearchMatch> batch;
        while (!pending.isEmpty() && !cancel->load() && found < kMaxMatches) {
            const QString dir = pending.takeFirst();
            QDirIterator di(dir, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
            while (di.hasNext() && !cancel->load() && found < kMaxMatches) {
                di.next();
                const QFileInfo fi = di.fileInfo();
                if (fi.isDir()) {
                    if (!FileExplorer::isExcludedDirName(fi.fileName()))
                        pending << fi.absoluteFilePath();
                    continue;
                }
                if (fi.size() > 2 * 1024 * 1024)
                    continue;
                QFile f(fi.absoluteFilePath());
                if (!f.open(QIODevice::ReadOnly))
                    continue;
                const QByteArray bytes = f.readAll();
                if (bytes.contains('\0'))
                    continue; // binario
                const QString rel = QDir(root).relativeFilePath(fi.absoluteFilePath());
                const QStringList lines = QString::fromUtf8(bytes).split('\n');
                for (int i = 0; i < lines.size() && found < kMaxMatches; ++i) {
                    auto m = re.match(lines.at(i));
                    if (m.hasMatch()) {
                        batch.push_back({rel, i + 1, int(m.capturedStart(0)) + 1, lines.at(i).trimmed().left(200)});
                        ++found;
                        if (batch.size() >= 40) {
                            QVector<SearchMatch> send = std::move(batch);
                            batch.clear();
                            QMetaObject::invokeMethod(self, [self, send] {
                                if (self && self->m_searching)
                                    self->appendMatches(send);
                            }, Qt::QueuedConnection);
                        }
                    }
                }
            }
        }
        QMetaObject::invokeMethod(self, [self, batch] {
            if (!self)
                return;
            if (!batch.isEmpty() && self->m_searching)
                self->appendMatches(batch);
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
