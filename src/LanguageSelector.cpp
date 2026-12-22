#include "LanguageSelector.h"

#include "ItalianDialogs.h"
#include "LanguageProfile.h"
#include "ThemeManager.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
constexpr int kLangIdRole = Qt::UserRole + 1;
constexpr int kHeaderRole = Qt::UserRole + 2;
} // namespace

LanguageSelectorPopup::LanguageSelectorPopup(QWidget *parent)
    : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint)
{
    setMinimumWidth(340);
    setMaximumWidth(420);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    m_filter = new QLineEdit;
    m_filter->setPlaceholderText(tr("Cerca linguaggio… (es. C, Rust, Go, Python, LaTeX)"));
    m_filter->installEventFilter(this);
    root->addWidget(m_filter);

    m_list = new QListWidget;
    m_list->setMaximumHeight(220);
    m_list->setUniformItemSizes(true);
    root->addWidget(m_list);

    // Messaggio strumento assente + pulsante Configura (spec §3)
    m_warningBox = new QWidget;
    auto *wl = new QHBoxLayout(m_warningBox);
    wl->setContentsMargins(8, 6, 8, 6);
    wl->setSpacing(6);
    m_warningLabel = new QLabel;
    m_warningLabel->setWordWrap(true);
    wl->addWidget(m_warningLabel, 1);
    m_configBtn = new QToolButton;
    m_configBtn->setText(tr("Configura"));
    wl->addWidget(m_configBtn);
    m_warningBox->hide();
    root->addWidget(m_warningBox);

    // Azioni contestuali
    m_actionsBox = new QWidget;
    m_actionsLayout = new QVBoxLayout(m_actionsBox);
    m_actionsLayout->setContentsMargins(0, 2, 0, 0);
    m_actionsLayout->setSpacing(3);
    root->addWidget(m_actionsBox);

    connect(m_filter, &QLineEdit::textChanged, this, &LanguageSelectorPopup::rebuildList);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        if (!it || it->data(kHeaderRole).toBool())
            return;
        acceptCurrentLanguage();
    });
    connect(m_list, &QListWidget::currentItemChanged, this, [this] { rebuildContextActions(); });
    connect(m_configBtn, &QToolButton::clicked, this, [this] {
        const QString id = currentHighlightedLangId().isEmpty() ? m_ctx.currentLangId : currentHighlightedLangId();
        hide();
        openToolConfigDialog(id, parentWidget());
        emit toolConfigured(id);
    });
}

void LanguageSelectorPopup::openAt(const QPoint &globalPos, const LanguageSelectorContext &ctx)
{
    m_ctx = ctx;
    m_filter->clear();
    rebuildList();
    rebuildContextActions();
    adjustSize();
    move(globalPos);
    show();
    m_filter->setFocus();
}

QString LanguageSelectorPopup::currentHighlightedLangId() const
{
    QListWidgetItem *it = m_list->currentItem();
    if (!it || it->data(kHeaderRole).toBool())
        return {};
    return it->data(kLangIdRole).toString();
}

void LanguageSelectorPopup::rebuildList()
{
    const auto &reg = LanguageRegistry::instance();
    const QString q = m_filter->text().trimmed().toLower();
    const QStringList recent = reg.recentLanguageIds();

    m_list->setUpdatesEnabled(false);
    m_list->clear();

    auto addHeader = [this](const QString &title) {
        auto *h = new QListWidgetItem(title);
        h->setFlags(Qt::NoItemFlags);
        h->setData(kHeaderRole, true);
        QFont f = h->font();
        f.setBold(true);
        f.setPointSize(qMax(8, f.pointSize() - 1));
        h->setFont(f);
        m_list->addItem(h);
    };

    auto addProfile = [this](const LanguageProfile &p) {
        const bool isCur = (p.id == m_ctx.currentLangId);
        QString label = (isCur ? QStringLiteral("✓ ") : QStringLiteral("   ")) + p.label;
        if (!p.extensions.isEmpty())
            label += QStringLiteral("  (") + p.extensions.mid(0, 3).join(QStringLiteral(", ")) + ')';
        auto *it = new QListWidgetItem(label);
        it->setData(kLangIdRole, p.id);
        it->setData(kHeaderRole, false);
        m_list->addItem(it);
        if (isCur)
            m_list->setCurrentItem(it);
    };

    if (q.isEmpty()) {
        addHeader(tr("Recenti"));
        for (const QString &rid : recent) {
            if (const LanguageProfile *p = reg.findById(rid))
                addProfile(*p);
        }
        addHeader(tr("Tutti i linguaggi"));
        for (const LanguageProfile &p : reg.profiles()) {
            if (!recent.contains(p.id))
                addProfile(p);
        }
    } else {
        for (const LanguageProfile &p : reg.profiles()) {
            const bool match = p.label.toLower().contains(q) || p.id.toLower().contains(q) ||
                               p.extensions.join(' ').toLower().contains(q);
            if (match)
                addProfile(p);
        }
    }

    // Seleziona la prima voce valida se nulla è selezionato
    if (!m_list->currentItem() || m_list->currentItem()->data(kHeaderRole).toBool()) {
        for (int i = 0; i < m_list->count(); ++i) {
            if (!m_list->item(i)->data(kHeaderRole).toBool()) {
                m_list->setCurrentRow(i);
                break;
            }
        }
    }
    m_list->setUpdatesEnabled(true);
    rebuildContextActions();
}

void LanguageSelectorPopup::rebuildContextActions()
{
    while (QLayoutItem *item = m_actionsLayout->takeAt(0)) {
        if (QWidget *w = item->widget())
            w->deleteLater();
        delete item;
    }

    const auto &reg = LanguageRegistry::instance();
    const QString targetLangId = currentHighlightedLangId().isEmpty() ? m_ctx.currentLangId : currentHighlightedLangId();
    const LanguageProfile *targetProf = reg.findById(targetLangId);
    const LanguageProfile *curProf = reg.findById(m_ctx.currentLangId);

    // Verifica strumenti del linguaggio evidenziato
    const ToolStatus st = reg.checkToolStatus(targetLangId);
    if (!st.summaryMessage.isEmpty()) {
        const ThemePalette &pal = ThemeManager::instance().palette();
        m_warningBox->setStyleSheet(QStringLiteral("background: %1; color: %2; border: 1px solid %3; border-radius: 4px;")
                                        .arg(pal.infoBannerBg.name(), pal.infoBannerFg.name(), pal.infoBannerBorder.name()));
        m_warningLabel->setText(st.summaryMessage);
        m_warningBox->show();
    } else {
        m_warningBox->hide();
    }

    auto addActionBtn = [this](const QString &text, const std::function<void()> &fn) {
        auto *btn = new QPushButton(text);
        btn->setStyleSheet(QStringLiteral("text-align: left; padding: 4px 8px;"));
        connect(btn, &QPushButton::clicked, this, [this, fn] {
            hide();
            fn();
        });
        m_actionsLayout->addWidget(btn);
    };

    // Nuova prova in <Linguaggio> (spec §1, §3)
    if (targetProf && targetProf->id != QLatin1String("text")) {
        addActionBtn(tr("Nuova prova in %1").arg(targetProf->label),
                     [this, id = targetProf->id] { emit newScratchRequested(id); });
    }

    // Modello minimo su richiesta (foglio vuoto o linguaggio con modello)
    if (curProf && !curProf->templateCode.isEmpty() && m_ctx.isEmptySheet) {
        addActionBtn(tr("Inserisci modello minimo %1").arg(curProf->label),
                     [this, id = curProf->id] { emit insertTemplateRequested(id); });
    }

    // Azioni specifiche LaTeX
    if (m_ctx.isLatex) {
        auto *engRow = new QWidget;
        auto *el = new QHBoxLayout(engRow);
        el->setContentsMargins(0, 2, 0, 2);
        el->setSpacing(4);
        el->addWidget(new QLabel(tr("Motore:")));
        for (const QPair<QString, QString> &opt :
             QList<QPair<QString, QString>>{{QString(), tr("Auto")}, {QStringLiteral("pdflatex"), QStringLiteral("pdfLaTeX")},
                                            {QStringLiteral("xelatex"), QStringLiteral("XeLaTeX")}, {QStringLiteral("lualatex"), QStringLiteral("LuaLaTeX")}}) {
            auto *b = new QToolButton;
            b->setText(opt.second);
            b->setCheckable(true);
            b->setChecked(m_ctx.latexEngine == opt.first);
            connect(b, &QToolButton::clicked, this, [this, eng = opt.first] {
                hide();
                emit latexEngineSelected(eng);
            });
            el->addWidget(b);
        }
        m_actionsLayout->addWidget(engRow);
        if (!m_ctx.latexMainFile.isEmpty()) {
            addActionBtn(tr("Documento principale: %1 (cambia…)").arg(m_ctx.latexMainFile),
                         [this] { emit latexMainFileChooseRequested(); });
        }
    } else {
        // Bersaglio F5 nel progetto (spec §3)
        if (!m_ctx.runTargets.isEmpty()) {
            auto *lbl = new QLabel(tr("Bersaglio F5:"));
            lbl->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 11px; margin-top: 2px;"));
            m_actionsLayout->addWidget(lbl);
            for (const QString &t : m_ctx.runTargets) {
                const bool sel = (t == m_ctx.selectedRunTarget);
                addActionBtn((sel ? QStringLiteral("● ") : QStringLiteral("○ ")) + t,
                             [this, t] { emit runTargetSelected(t); });
            }
        }
        addActionBtn(tr("Comando F5 personalizzato…"), [this] { emit customRunCommandRequested(); });
    }

    // Strumenti e profili JSON
    auto *bottomRow = new QWidget;
    auto *bl = new QHBoxLayout(bottomRow);
    bl->setContentsMargins(0, 2, 0, 0);
    bl->setSpacing(4);
    auto *cfgBtn = new QPushButton(tr("Configura strumenti…"));
    connect(cfgBtn, &QPushButton::clicked, this, [this, targetLangId] {
        hide();
        openToolConfigDialog(targetLangId, parentWidget());
        emit toolConfigured(targetLangId);
    });
    auto *jsonBtn = new QPushButton(tr("Profilo JSON…"));
    connect(jsonBtn, &QPushButton::clicked, this, [this] {
        hide();
        emit newJsonProfileRequested();
    });
    bl->addWidget(cfgBtn);
    bl->addWidget(jsonBtn);
    m_actionsLayout->addWidget(bottomRow);
}

void LanguageSelectorPopup::acceptCurrentLanguage()
{
    const QString id = currentHighlightedLangId();
    if (id.isEmpty())
        return;
    LanguageRegistry::instance().recordUsed(id);
    hide();
    emit languageSelected(id);
}

bool LanguageSelectorPopup::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_filter && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Down || ke->key() == Qt::Key_Up) {
            const int dir = ke->key() == Qt::Key_Down ? 1 : -1;
            const int n = m_list->count();
            if (n > 0) {
                int row = m_list->currentRow();
                for (int tries = 0; tries < n; ++tries) {
                    row = (row + dir + n) % n;
                    if (!m_list->item(row)->data(kHeaderRole).toBool()) {
                        m_list->setCurrentRow(row);
                        break;
                    }
                }
            }
            return true;
        }
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            acceptCurrentLanguage();
            return true;
        }
        if (ke->key() == Qt::Key_Escape) {
            hide();
            emit popupClosed();
            return true;
        }
    }
    return QDialog::eventFilter(obj, e);
}

void LanguageSelectorPopup::hideEvent(QHideEvent *e)
{
    QDialog::hideEvent(e);
#ifdef __APPLE__
    // Su macOS la finestra principale resta inattiva dopo un popup e le scorciatoie non scattano.
    // Altrove ci pensa il gestore delle finestre: forzarlo toglierebbe il fuoco a un'altra applicazione.
    if (QWidget *p = parentWidget(); p && p->window()->isVisible())
        p->window()->activateWindow();
#endif
}

void LanguageSelectorPopup::openToolConfigDialog(const QString &langId, QWidget *parent)
{
    auto &reg = LanguageRegistry::instance();
    const LanguageProfile *p = reg.findById(langId);
    if (!p)
        return;

    QDialog dlg(parent);
    dlg.setWindowTitle(tr("Configura strumenti — %1").arg(p->label));
    dlg.setMinimumWidth(460);

    auto *layout = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout;

    auto makePicker = [&](const QString &role, const QString &placeholder) {
        auto *row = new QWidget;
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(0, 0, 0, 0);
        auto *edit = new QLineEdit(reg.configuredTool(langId, role));
        edit->setPlaceholderText(placeholder);
        auto *browse = new QPushButton(tr("Sfoglia…"));
        connect(browse, &QPushButton::clicked, &dlg, [&dlg, edit] {
            const QString f = QFileDialog::getOpenFileName(&dlg, tr("Scegli eseguibile"));
            if (!f.isEmpty())
                edit->setText(f);
        });
        hl->addWidget(edit, 1);
        hl->addWidget(browse);
        return QPair<QWidget *, QLineEdit *>{row, edit};
    };

    const QString defBuild = p->isLatex ? QStringLiteral("pdflatex")
                                        : (!p->runSteps.isEmpty() ? p->runSteps.first().program : QString());
    auto [buildRow, buildEdit] = makePicker(QStringLiteral("compiler"),
                                            defBuild.isEmpty() ? tr("Predefinito di sistema") : tr("Predefinito: %1").arg(defBuild));
    auto [lspRow, lspEdit] = makePicker(QStringLiteral("lsp"),
                                        p->languageServer.program.isEmpty()
                                            ? tr("Nessun server LSP")
                                            : tr("Predefinito: %1").arg(p->languageServer.program));

    form->addRow(tr("Compilatore / Interprete:"), buildRow);
    form->addRow(tr("Server LSP:"), lspRow);
    layout->addLayout(form);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    ItalianDialogs::localizeButtonBox(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    if (dlg.exec() == QDialog::Accepted) {
        reg.setConfiguredTool(langId, QStringLiteral("compiler"), buildEdit->text());
        reg.setConfiguredTool(langId, QStringLiteral("lsp"), lspEdit->text());
    }
}
