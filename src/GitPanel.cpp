#include "GitPanel.h"
#include "Icons.h"

#include "ItalianDialogs.h"
#include "ThemeManager.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
constexpr int kRelPathRole = Qt::UserRole + 1;
constexpr int kUntrackedRole = Qt::UserRole + 2;
constexpr int kRepoGenRole = Qt::UserRole + 3;

class GitFileDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);

        const ThemePalette &p = ThemeManager::instance().palette();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        // Sfondo selezione / hover
        if (opt.state & QStyle::State_Selected)
            painter->fillRect(opt.rect, p.selectionBg);
        else if (opt.state & QStyle::State_MouseOver)
            painter->fillRect(opt.rect, p.hoverBg);

        // Casella di spunta allineata verticalmente con 8 px di spazio prima del nome file
        const int boxSize = 14;
        const int boxX = opt.rect.left() + 4;
        const int boxY = opt.rect.top() + (opt.rect.height() - boxSize) / 2;
        const QRect boxRect(boxX, boxY, boxSize, boxSize);

        const auto cs = static_cast<Qt::CheckState>(index.data(Qt::CheckStateRole).toInt());
        if (cs == Qt::Checked) {
            painter->setPen(QPen(p.accentBg, 1.0));
            painter->setBrush(p.accentBg);
            painter->drawRoundedRect(boxRect, 3, 3);
            painter->setPen(QPen(p.accentFg, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->drawLine(boxRect.left() + 3, boxRect.top() + 7, boxRect.left() + 6, boxRect.top() + 10);
            painter->drawLine(boxRect.left() + 6, boxRect.top() + 10, boxRect.left() + 11, boxRect.top() + 4);
        } else if (cs == Qt::PartiallyChecked) {
            painter->setPen(QPen(p.accentBg, 1.2));
            painter->setBrush(p.selectionBg);
            painter->drawRoundedRect(boxRect, 3, 3);
            painter->setPen(QPen(p.accentText, 2.0, Qt::SolidLine, Qt::RoundCap));
            painter->drawLine(boxRect.left() + 3, boxRect.center().y(), boxRect.right() - 3, boxRect.center().y());
        } else {
            painter->setPen(QPen(p.fgMuted, 1.1));
            painter->setBrush(p.bg);
            painter->drawRoundedRect(boxRect, 3, 3);
        }

        // Testo nome file + badge ben separato dal quadratino
        const QRect textRect(boxRect.right() + 9, opt.rect.top(),
                             opt.rect.width() - (boxRect.right() - opt.rect.left()) - 13, opt.rect.height());
        painter->setPen((opt.state & QStyle::State_Selected) ? p.selectionFg : p.fg);
        painter->setFont(opt.font);
        const QString elided = painter->fontMetrics().elidedText(opt.text, Qt::ElideMiddle, qMax(10, textRect.width()));
        painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, elided);

        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize sz = QStyledItemDelegate::sizeHint(option, index);
        sz.setHeight(qMax(sz.height(), 24));
        return sz;
    }
};
} // namespace

GitPanel::GitPanel(QWidget *parent) : QWidget(parent), m_git(new GitClient(this))
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_stack = new QStackedWidget;
    root->addWidget(m_stack, 1);

    // -------------------------------------------------------- Pagina 0: nessun repo
    m_noRepoPage = new QWidget;
    auto *nrl = new QVBoxLayout(m_noRepoPage);
    nrl->setContentsMargins(12, 16, 12, 12);
    nrl->setSpacing(10);
    auto *nrTitle = new QLabel(tr("Nessun repository Git in questa cartella."));
    nrTitle->setWordWrap(true);
    nrl->addWidget(nrTitle);

    m_initBtn = new QPushButton(tr("Inizializza"));
    m_initBtn->setProperty("primary", true);
    connect(m_initBtn, &QPushButton::clicked, m_git, &GitClient::initRepository);
    nrl->addWidget(m_initBtn);

    m_cloneBtn = new QPushButton(tr("Clona…"));
    connect(m_cloneBtn, &QPushButton::clicked, this, &GitPanel::openCloneDialog);
    nrl->addWidget(m_cloneBtn);
    nrl->addStretch();
    m_stack->addWidget(m_noRepoPage);

    // -------------------------------------------------------- Pagina 1: repository attivo
    m_repoPage = new QWidget;
    auto *rl = new QVBoxLayout(m_repoPage);
    rl->setContentsMargins(8, 6, 8, 8);
    rl->setSpacing(6);

    // Riga branch + aggiorna stato
    auto *topRow = new QHBoxLayout;
    topRow->setSpacing(4);
    m_branchBtn = new QToolButton;
    m_branchBtn->setText(tr("main"));
    m_branchBtn->setProperty("dropdown", true);
    m_branchBtn->setToolTip(tr("Cerca, crea o cambia ramo"));
    m_branchBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(m_branchBtn, &QToolButton::clicked, this, &GitPanel::openBranchDialog);
    topRow->addWidget(m_branchBtn, 1);

    m_refreshBtn = new QToolButton;
    Icons::bind(m_refreshBtn, Icons::Id::Refresh);
    m_refreshBtn->setToolTip(tr("Aggiorna stato Git locale"));
    connect(m_refreshBtn, &QToolButton::clicked, this, &GitPanel::refreshNow);
    topRow->addWidget(m_refreshBtn);
    rl->addLayout(topRow);

    // Riga remoto: Aggiorna / Pubblica (o Riprova pubblicazione)
    auto *remRow = new QHBoxLayout;
    remRow->setSpacing(4);
    m_updateBtn = new QPushButton(tr("Aggiorna"));
    m_updateBtn->setToolTip(tr("Recupera dal remoto e avanza solo con fast-forward"));
    connect(m_updateBtn, &QPushButton::clicked, this, &GitPanel::triggerUpdate);
    m_publishBtn = new QPushButton(tr("Pubblica"));
    m_publishBtn->setToolTip(tr("Esegue il push esplicito del ramo corrente"));
    connect(m_publishBtn, &QPushButton::clicked, this, [this] { triggerPublish(false); });
    remRow->addWidget(m_updateBtn, 1);
    remRow->addWidget(m_publishBtn, 1);
    rl->addLayout(remRow);

    // Elenco file con spunta a 3 stati
    auto *filesHdr = new QLabel(tr("Modifiche (spunta per preparare, clic per differenze):"));
    filesHdr->setStyleSheet(QStringLiteral("font-size: 11px;"));
    rl->addWidget(filesHdr);

    m_files = new QListWidget;
    m_files->setUniformItemSizes(true);
    m_files->setItemDelegate(new GitFileDelegate(m_files));
    connect(m_files, &QListWidget::itemChanged, this, &GitPanel::onItemChanged);
    connect(m_files, &QListWidget::itemClicked, this, &GitPanel::onItemClicked);
    rl->addWidget(m_files, 1);

    // Sezione Commit locale
    m_stagedSummary = new QLabel(tr("Nessun file preparato nell'indice."));
    m_stagedSummary->setWordWrap(true);
    m_stagedSummary->setStyleSheet(QStringLiteral("font-size: 11px;"));
    rl->addWidget(m_stagedSummary);

    m_commitMsg = new QPlainTextEdit;
    m_commitMsg->setPlaceholderText(tr("Messaggio del commit…"));
    m_commitMsg->setFixedHeight(64);
    rl->addWidget(m_commitMsg);

    m_commitBtn = new QPushButton(tr("Commit locale"));
    m_commitBtn->setProperty("primary", true);
    connect(m_commitBtn, &QPushButton::clicked, this, [this] { triggerCommit(m_commitMsg->toPlainText()); });
    rl->addWidget(m_commitBtn);

    m_feedback = new QLabel;
    m_feedback->setWordWrap(true);
    m_feedback->hide();
    rl->addWidget(m_feedback);

    m_stack->addWidget(m_repoPage);

    // -------------------------------------------------------- Pagina 2: progetto non attendibile (#4)
    m_untrustedPage = new QWidget;
    auto *utl = new QVBoxLayout(m_untrustedPage);
    utl->setContentsMargins(12, 16, 12, 12);
    utl->setSpacing(10);
    auto *utLabel = new QLabel(tr("Repository Git rilevato.\nAbilita gli strumenti del progetto per usare Git "
                                  "(impedisce l'esecuzione automatica di hook o monitor del repository)."));
    utLabel->setWordWrap(true);
    utl->addWidget(utLabel);
    m_enableTrustBtn = new QPushButton(tr("Abilita strumenti del progetto"));
    m_enableTrustBtn->setProperty("primary", true);
    connect(m_enableTrustBtn, &QPushButton::clicked, this, &GitPanel::enableProjectTrustRequested);
    utl->addWidget(m_enableTrustBtn);
    utl->addStretch();
    m_stack->addWidget(m_untrustedPage);

    // Connessioni GitClient
    connect(m_git, &GitClient::statusUpdated, this, &GitPanel::onStatusUpdated);
    connect(m_git, &GitClient::fileDiffReady, this, &GitPanel::showDiffRequested);
    connect(m_git, &GitClient::operationFinished, this, [this](const QString &op, bool ok, const QString &msg) {
        setFeedback(op + QStringLiteral(": ") + msg, !ok);
        if (ok && op == tr("Commit locale")) {
            m_commitMsg->clear();
            m_lastPushFailed = false;
            updatePublishButton();
        }
    });
    connect(m_git, &GitClient::pushFinished, this, [this](bool ok, const QString &msg) {
        m_lastPushFailed = !ok;
        updatePublishButton();
        if (ok)
            setFeedback(msg, false);
        else
            setFeedback(tr("Pubblicazione non riuscita (il commit locale resta al sicuro):\n%1").arg(msg), true);
    });
    connect(m_git, &GitClient::updateFinished, this, [this](GitClient::UpdateOutcome outcome, const QString &msg) {
        const bool isErr = (outcome == GitClient::UpdateOutcome::Error || outcome == GitClient::UpdateOutcome::Diverged);
        setFeedback(msg, isErr);
    });
    connect(m_git, &GitClient::checkoutConflict, this,
            [this](const QString &branch, const QStringList &files, const QString &) {
                setFeedback(tr("Impossibile passare al ramo «%1» per modifiche incompatibili nei file:\n• %2")
                                .arg(branch, files.join(QStringLiteral("\n• "))),
                            true);
            });
    connect(m_git, &GitClient::repositoryCloned, this, &GitPanel::openClonedFolderRequested);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &GitPanel::applyTheme);

    applyTheme();
}

void GitPanel::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_stagedSummary->setStyleSheet(QStringLiteral("color: %1; font-size: 11px;").arg(p.fgMuted.name()));
}

void GitPanel::setProjectContext(quint64 projectId, const QString &dirPath, bool trusted)
{
    const QString normDir = dirPath.isEmpty() ? QString() : QDir(dirPath).absolutePath();
    // N10: idempotente — riaprire un file nello stesso progetto già attendibile non annulla
    // mai un commit pendente o la coda Git!
    if (m_ctxInitialized && projectId == m_ctxProjectId && normDir == m_ctxDir && trusted == m_ctxTrusted)
        return;
    m_ctxInitialized = true;
    m_ctxProjectId = projectId;
    m_ctxDir = normDir;
    m_ctxTrusted = trusted;

    m_lastPushFailed = false;
    m_refreshDiffAfterStatus = false;
    m_selectedRelPath.clear();
    // #14: annulla sempre qualsiasi commit pendente al cambio/chiusura di repository!
    m_pendingCommitMessage.clear();
    m_pendingCommitRepoGen = 0;
    m_feedback->hide();
    // N4: svuota e disabilita immediatamente la lista al cambio repository così nessuna riga del
    // vecchio progetto A può preparare un file omonimo in B mentre lo status di B è in volo!
    m_updatingList = true;
    m_files->clear();
    m_files->setEnabled(false);
    m_updatingList = false;
    updatePublishButton();
    m_git->setContext(projectId, normDir, trusted);
}

void GitPanel::setPublishConfirmHookForTest(std::function<bool(const QString &, const GitPushTarget &)> hook)
{
    m_publishConfirmHook = std::move(hook);
}

void GitPanel::setProjectDir(const QString &dirPath)
{
    setProjectContext(0, dirPath, true);
}

void GitPanel::scheduleRefresh()
{
    m_git->scheduleRefresh(150);
}

void GitPanel::refreshNow()
{
    m_git->refreshStatusNow();
}

void GitPanel::updatePublishButton()
{
    const auto &st = m_git->lastStatus();
    if (m_lastPushFailed) {
        m_publishBtn->setText(tr("Riprova pubblicazione"));
    } else if (st.ahead > 0) {
        m_publishBtn->setText(tr("Pubblica (↑%1)").arg(st.ahead));
    } else {
        m_publishBtn->setText(tr("Pubblica"));
    }
}

QString GitPanel::publishButtonText() const { return m_publishBtn->text(); }
QString GitPanel::feedbackText() const { return m_feedback->text(); }
QString GitPanel::stagedSummaryText() const { return m_stagedSummary->text(); }

void GitPanel::setFeedback(const QString &text, bool isError)
{
    const ThemePalette &p = ThemeManager::instance().palette();
    m_feedback->setStyleSheet(QStringLiteral("color: %1; font-size: 11px; padding: 4px;")
                                  .arg(isError ? p.errorFg.name() : p.successFg.name()));
    m_feedback->setText(text);
    m_feedback->setVisible(!text.isEmpty());
}

void GitPanel::onStatusUpdated(const GitStatusSnapshot &st)
{
    if (st.repoGen != 0 && st.repoGen != m_git->repoGen())
        return;
    if (st.untrustedRepoDetected) {
        m_stack->setCurrentWidget(m_untrustedPage);
        emit statusSummaryChanged({}, 0, false);
        return;
    }
    if (!st.isRepo) {
        m_stack->setCurrentWidget(m_noRepoPage);
        emit statusSummaryChanged({}, 0, false);
        return;
    }

    m_stack->setCurrentWidget(m_repoPage);
    QString branchText = st.branch.isEmpty() ? QStringLiteral("HEAD") : st.branch;
    if (st.ahead > 0 || st.behind > 0)
        branchText += QStringLiteral("  ↑%1 ↓%2").arg(st.ahead).arg(st.behind);
    m_branchBtn->setText(branchText);
    updatePublishButton();

    m_updatingList = true;
    m_files->setUpdatesEnabled(false);
    m_files->clear();
    m_files->setEnabled(true);

    bool selectedStillPresent = false;
    bool selectedUntracked = false;
    for (const GitFileEntry &fe : st.files) {
        QString badge;
        if (fe.untracked)
            badge = QStringLiteral("[?]");
        else if (fe.unmerged)
            badge = QStringLiteral("[!]");
        else if (fe.checkState() == Qt::PartiallyChecked)
            badge = QStringLiteral("[%1%2 parziale]").arg(fe.indexStatus).arg(fe.workTreeStatus);
        else if (fe.hasStaged())
            badge = QStringLiteral("[%1 preparato]").arg(fe.indexStatus);
        else
            badge = QStringLiteral("[%1]").arg(fe.workTreeStatus);

        auto *it = new QListWidgetItem(fe.relPath + QStringLiteral("   ") + badge);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        it->setCheckState(fe.checkState());
        it->setData(kRelPathRole, fe.relPath);
        it->setData(kUntrackedRole, fe.untracked);
        it->setData(kRepoGenRole, QVariant::fromValue<qulonglong>(st.repoGen));
        it->setToolTip(fe.relPath);
        m_files->addItem(it);
        if (fe.relPath == m_selectedRelPath) {
            m_files->setCurrentItem(it);
            selectedStillPresent = true;
            selectedUntracked = fe.untracked;
        }
    }

    m_files->setUpdatesEnabled(true);
    m_updatingList = false;

    // Aggiorna automaticamente il riquadro differenze dopo stage/unstage dalla spunta!
    if (m_refreshDiffAfterStatus) {
        m_refreshDiffAfterStatus = false;
        if (!m_selectedRelPath.isEmpty()) {
            if (selectedStillPresent)
                m_git->requestFileDiff(m_selectedRelPath, selectedUntracked);
            else
                emit showDiffRequested(m_selectedRelPath, {}, {});
        }
    }

    const QStringList staged = st.stagedFiles();
    if (staged.isEmpty()) {
        m_stagedSummary->setText(tr("Nessun file preparato nell'indice."));
    } else {
        const QString preview = staged.size() <= 4 ? staged.join(QStringLiteral(", "))
                                                   : (staged.mid(0, 4).join(QStringLiteral(", ")) + QStringLiteral(" …"));
        m_stagedSummary->setText(tr("Nell'indice (%1): %2").arg(staged.size()).arg(preview));
    }

    emit statusSummaryChanged(st.branch, st.modifiedCount(), true);

    // #14: esegue il commit pendente SOLO se appartiene ancora alla stessa generazione di repository!
    if (!m_pendingCommitMessage.isEmpty()) {
        const QString msg = m_pendingCommitMessage;
        const quint64 commitGen = m_pendingCommitRepoGen;
        m_pendingCommitMessage.clear();
        m_pendingCommitRepoGen = 0;
        if (commitGen == m_git->repoGen()) {
            if (staged.isEmpty()) {
                setFeedback(tr("Nessuna modifica preparata nell'indice: seleziona almeno un file prima del commit."), true);
            } else {
                m_git->commitStaged(msg);
            }
        }
    }
}

void GitPanel::onItemChanged(QListWidgetItem *item)
{
    if (m_updatingList || !item)
        return;
    // N4: ignora rigorosamente righe appartenenti a una generazione precedente di repository!
    const quint64 itemGen = item->data(kRepoGenRole).toULongLong();
    if (itemGen != 0 && itemGen != m_git->repoGen())
        return;
    const QString rel = item->data(kRelPathRole).toString();
    if (rel.isEmpty())
        return;
    // Aggiorna automaticamente il riquadro differenze al completamento di stage/unstage!
    m_selectedRelPath = rel;
    m_refreshDiffAfterStatus = true;
    if (item->checkState() == Qt::Checked)
        m_git->stageFile(rel);
    else
        m_git->unstageFile(rel);
}

void GitPanel::onItemClicked(QListWidgetItem *item)
{
    if (!item)
        return;
    const quint64 itemGen = item->data(kRepoGenRole).toULongLong();
    if (itemGen != 0 && itemGen != m_git->repoGen())
        return;
    m_selectedRelPath = item->data(kRelPathRole).toString();
    const bool untracked = item->data(kUntrackedRole).toBool();
    if (!m_selectedRelPath.isEmpty())
        m_git->requestFileDiff(m_selectedRelPath, untracked);
}

void GitPanel::triggerCommit(const QString &message)
{
    const QString msg = message.trimmed();
    if (msg.isEmpty()) {
        setFeedback(tr("Inserisci un messaggio di commit prima di continuare."), true);
        m_commitMsg->setFocus();
        return;
    }
    // Prima del commit aggiorna sempre il riepilogo dell'indice (spec §5), legato a repoGen (#14)
    m_pendingCommitMessage = msg;
    m_pendingCommitRepoGen = m_git->repoGen();
    m_git->refreshStatusNow();
}

void GitPanel::triggerPublish(bool skipConfirmDialog)
{
    const auto &st = m_git->lastStatus();
    if (!st.isRepo)
        return;
    const quint64 gen = m_git->repoGen();
    // #15: risolve il bersaglio effettivo di push (pushRemote / remote.pushDefault / @{push})
    // PRIMA della conferma e spinge esplicitamente quel remoto e ref!
    m_git->resolvePushTarget([this, gen, skipConfirmDialog](const GitPushTarget &target) {
        if (gen != m_git->repoGen())
            return;
        if (!target.ok) {
            setFeedback(target.error, true);
            return;
        }
        if (!skipConfirmDialog) {
            const QStringList urls = !target.pushUrls.isEmpty() ? target.pushUrls
                                                                : (target.remoteUrl.isEmpty() ? QStringList{} : QStringList{target.remoteUrl});
            const QString urlNote = urls.isEmpty() ? QString() : (QStringLiteral("\n") + urls.join(QLatin1Char('\n')));
            const QString prompt =
                tr("Pubblicare il ramo locale «%1» su «%2»?%3\n(Push normale, mai forzato.)")
                    .arg(target.localBranch, target.displayDest(), urlNote);
            const bool confirmed = m_publishConfirmHook
                                       ? m_publishConfirmHook(prompt, target)
                                       : ItalianDialogs::askConfirm(this, tr("Pubblica modifiche"), prompt,
                                                                    tr("Pubblica"), false, false);
            if (!confirmed)
                return;
        }
        m_git->pushResolved(target);
    });
}

void GitPanel::triggerUpdate()
{
    m_git->updateFastForward();
}

void GitPanel::openBranchDialog()
{
    auto *dlg = new QDialog(this);
    dlg->setWindowTitle(tr("Rami Git"));
    dlg->resize(380, 340);
    auto *vl = new QVBoxLayout(dlg);

    auto *filter = new QLineEdit;
    filter->setPlaceholderText(tr("Cerca ramo o scrivi un nome per crearlo…"));
    vl->addWidget(filter);

    auto *list = new QListWidget;
    vl->addWidget(list, 1);

    auto *btnRow = new QHBoxLayout;
    auto *switchBtn = new QPushButton(tr("Cambia ramo"));
    switchBtn->setProperty("primary", true);
    auto *createBtn = new QPushButton(tr("Crea ramo"));
    auto *closeBtn = new QPushButton(tr("Chiudi"));
    btnRow->addWidget(switchBtn);
    btnRow->addWidget(createBtn);
    btnRow->addStretch();
    btnRow->addWidget(closeBtn);
    vl->addLayout(btnRow);

    QStringList allBranches;
    QString current;
    auto refill = [list, filter, &allBranches, &current] {
        const QString q = filter->text().trimmed().toLower();
        list->clear();
        for (const QString &b : allBranches) {
            if (!q.isEmpty() && !b.toLower().contains(q))
                continue;
            auto *it = new QListWidgetItem((b == current ? QStringLiteral("✓ ") : QStringLiteral("   ")) + b);
            it->setData(Qt::UserRole, b);
            list->addItem(it);
            if (b == current)
                list->setCurrentItem(it);
        }
    };

    QMetaObject::Connection conn = connect(m_git, &GitClient::branchesReady, dlg,
                                           [&allBranches, &current, refill](const QStringList &bs, const QString &cur) {
                                               allBranches = bs;
                                               current = cur;
                                               refill();
                                           });
    connect(filter, &QLineEdit::textChanged, dlg, refill);
    connect(switchBtn, &QPushButton::clicked, dlg, [this, dlg, list] {
        if (auto *it = list->currentItem()) {
            const QString b = it->data(Qt::UserRole).toString();
            if (!b.isEmpty())
                m_git->checkoutBranch(b);
            dlg->accept();
        }
    });
    connect(list, &QListWidget::itemDoubleClicked, dlg, [switchBtn] { switchBtn->click(); });
    connect(createBtn, &QPushButton::clicked, dlg, [this, dlg, filter] {
        const QString name = filter->text().trimmed();
        if (!name.isEmpty()) {
            m_git->createBranch(name);
            dlg->accept();
        }
    });
    connect(closeBtn, &QPushButton::clicked, dlg, &QDialog::reject);

    m_git->listBranches();
    dlg->exec();
    disconnect(conn);
    dlg->deleteLater();
}

void GitPanel::openCloneDialog()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Clona repository Git"));
    dlg.setMinimumWidth(460);
    auto *vl = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout;

    auto *urlEdit = new QLineEdit;
    urlEdit->setPlaceholderText(tr("https://… oppure percorso repository locale"));
    auto *destRow = new QWidget;
    auto *hl = new QHBoxLayout(destRow);
    hl->setContentsMargins(0, 0, 0, 0);
    auto *destEdit = new QLineEdit(m_git->repositoryDir());
    auto *browse = new QPushButton(tr("Sfoglia…"));
    connect(browse, &QPushButton::clicked, &dlg, [&dlg, destEdit] {
        const QString d = QFileDialog::getExistingDirectory(&dlg, tr("Cartella di destinazione"));
        if (!d.isEmpty())
            destEdit->setText(d);
    });
    hl->addWidget(destEdit, 1);
    hl->addWidget(browse);

    form->addRow(tr("URL / Sorgente:"), urlEdit);
    form->addRow(tr("Destinazione:"), destRow);
    vl->addLayout(form);

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    ItalianDialogs::localizeButtonBox(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    vl->addWidget(bb);

    if (dlg.exec() == QDialog::Accepted && !urlEdit->text().trimmed().isEmpty() && !destEdit->text().trimmed().isEmpty()) {
        m_git->cloneRepository(urlEdit->text().trimmed(), destEdit->text().trimmed());
    }
}
