#include "NotificationBanners.h"
#include "Icons.h"

#include "LanguageProfile.h"
#include "ThemeManager.h"

#include <QHBoxLayout>
#include <QVBoxLayout>

NotificationBanners::NotificationBanners(QWidget *parent)
    : QWidget(parent)
{
    auto *vl = new QVBoxLayout(this);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    // 1. Fiducia progetto
    m_trustBar = new QWidget;
    auto *tl = new QHBoxLayout(m_trustBar);
    tl->setContentsMargins(10, 4, 10, 4);
    m_trustLabel = new QLabel(
        tr("Progetto aperto in sola modifica: compilazione ed esecuzione sono disattivate finché non le abiliti."));
    tl->addWidget(m_trustLabel, 1);
    auto *trustBtn = new QToolButton;
    trustBtn->setText(tr("Abilita strumenti del progetto"));
    connect(trustBtn, &QToolButton::clicked, this, &NotificationBanners::enableTrustRequested);
    tl->addWidget(trustBtn);
    m_trustBar->hide();
    vl->addWidget(m_trustBar);

    // 2. Modifiche esterne sul disco
    m_conflictBar = new QWidget;
    auto *cfl = new QHBoxLayout(m_conflictBar);
    cfl->setContentsMargins(10, 4, 10, 4);
    m_conflictLabel = new QLabel(tr("Il file è cambiato sul disco da un programma esterno."));
    cfl->addWidget(m_conflictLabel, 1);
    auto *cmpBtn = new QToolButton;
    cmpBtn->setText(tr("Confronta…"));
    connect(cmpBtn, &QToolButton::clicked, this, &NotificationBanners::compareExternalRequested);
    auto *reloadBtn = new QToolButton;
    reloadBtn->setText(tr("Ricarica dal disco"));
    connect(reloadBtn, &QToolButton::clicked, this, &NotificationBanners::reloadFromDiskRequested);
    auto *keepBtn = new QToolButton;
    keepBtn->setText(tr("Ignora"));
    connect(keepBtn, &QToolButton::clicked, this, [this] {
        m_conflictBar->hide();
        emit dismissConflictRequested();
    });
    cfl->addWidget(cmpBtn);
    cfl->addWidget(reloadBtn);
    cfl->addWidget(keepBtn);
    m_conflictBar->hide();
    vl->addWidget(m_conflictBar);

    // 3. Strumento assente
    m_toolWarningBar = new QWidget;
    auto *twl = new QHBoxLayout(m_toolWarningBar);
    twl->setContentsMargins(10, 3, 10, 3);
    m_toolWarningLabel = new QLabel;
    twl->addWidget(m_toolWarningLabel, 1);
    auto *cfgToolBtn = new QToolButton;
    cfgToolBtn->setText(tr("Configura"));
    connect(cfgToolBtn, &QToolButton::clicked, this, &NotificationBanners::configureToolRequested);
    auto *dismissWarn = new QToolButton;
    Icons::bind(dismissWarn, Icons::Id::Close);
    dismissWarn->setToolTip(tr("Nascondi avviso"));
    connect(dismissWarn, &QToolButton::clicked, m_toolWarningBar, &QWidget::hide);
    twl->addWidget(cfgToolBtn);
    twl->addWidget(dismissWarn);
    m_toolWarningBar->hide();
    vl->addWidget(m_toolWarningBar);

    // 4. Proposta linguaggio per fogli senza nome
    m_langProposalBar = new QWidget;
    auto *lpl = new QHBoxLayout(m_langProposalBar);
    lpl->setContentsMargins(10, 3, 10, 3);
    m_langProposalLabel = new QLabel;
    lpl->addWidget(m_langProposalLabel, 1);
    m_langProposalAcceptBtn = new QToolButton;
    connect(m_langProposalAcceptBtn, &QToolButton::clicked, this, [this] {
        m_langProposalBar->hide();
        emit acceptLanguageProposalRequested();
    });
    auto *dismissProp = new QToolButton;
    dismissProp->setText(tr("Ignora"));
    connect(dismissProp, &QToolButton::clicked, this, [this] {
        m_langProposalBar->hide();
        emit dismissLanguageProposalRequested();
    });
    lpl->addWidget(m_langProposalAcceptBtn);
    lpl->addWidget(dismissProp);
    m_langProposalBar->hide();
    vl->addWidget(m_langProposalBar);

    // 5. Errore caricamento / codifica con perdita (#3, #8, N2)
    m_encodingBar = new QWidget;
    auto *ebl = new QHBoxLayout(m_encodingBar);
    ebl->setContentsMargins(10, 4, 10, 4);
    m_encodingLabel = new QLabel;
    ebl->addWidget(m_encodingLabel, 1);
    m_reopenWin1252Btn = new QToolButton;
    m_reopenWin1252Btn->setText(tr("Riapri in Windows-1252"));
    connect(m_reopenWin1252Btn, &QToolButton::clicked, this,
            [this] { emit reopenEncodingRequested(TextEncoding::Windows1252); });
    m_reopenLatin1Btn = new QToolButton;
    m_reopenLatin1Btn->setText(tr("Riapri in ISO-8859-1"));
    connect(m_reopenLatin1Btn, &QToolButton::clicked, this,
            [this] { emit reopenEncodingRequested(TextEncoding::Latin1); });
    ebl->addWidget(m_reopenWin1252Btn);
    ebl->addWidget(m_reopenLatin1Btn);
    m_encodingBar->hide();
    vl->addWidget(m_encodingBar);

    // 6. Errore persistenza bozza autosalvataggio (N7)
    m_draftErrorBar = new QWidget;
    auto *del = new QHBoxLayout(m_draftErrorBar);
    del->setContentsMargins(10, 4, 10, 4);
    m_draftErrorLabel = new QLabel;
    del->addWidget(m_draftErrorLabel, 1);
    auto *retryDraftBtn = new QToolButton;
    retryDraftBtn->setText(tr("Riprova ora"));
    connect(retryDraftBtn, &QToolButton::clicked, this, &NotificationBanners::retryDraftSaveRequested);
    del->addWidget(retryDraftBtn);
    m_draftErrorBar->hide();
    vl->addWidget(m_draftErrorBar);
}

void NotificationBanners::updateForDocument(const DocumentRecord *d, bool isScratchProject, bool isProjectTrusted)
{
    const bool sampleActive = d && d->isBuiltinSample;
    m_trustBar->setVisible(!isScratchProject && !isProjectTrusted && !sampleActive);

    m_conflictBar->setVisible(d && d->externalConflict);

    if (d && d->loadState == LoadState::LoadFailed) {
        m_encodingLabel->setText(tr("Impossibile leggere il file: %1 (scheda in sola lettura).").arg(d->loadError));
        m_reopenWin1252Btn->hide();
        m_reopenLatin1Btn->hide();
        m_encodingBar->show();
    } else if (d && d->decodeLossy) {
        m_encodingLabel->setText(
            tr("Questo file contiene byte non UTF-8: il salvataggio è bloccato per evitare perdite. Scegli la codifica originale:"));
        m_reopenWin1252Btn->show();
        m_reopenLatin1Btn->show();
        m_encodingBar->show();
    } else {
        m_encodingBar->hide();
    }

    if (d && d->draftPersistFailed) {
        m_draftErrorLabel->setText(
            tr("Autosalvataggio della bozza non riuscito: %1 (nuovo tentativo automatico ogni 5 s).")
                .arg(d->lastDraftError.isEmpty() ? tr("errore di scrittura su disco") : d->lastDraftError));
        m_draftErrorBar->show();
    } else {
        m_draftErrorBar->hide();
    }

    if (d && !d->proposedLanguageId.isEmpty() && !d->proposalDismissed && !d->userChoseLanguage) {
        const LanguageProfile *p = LanguageRegistry::instance().findById(d->proposedLanguageId);
        const QString name = p ? p->label : d->proposedLanguageId;
        m_langProposalLabel->setText(tr("Sembra codice %1: attivare evidenziazione e indentazione?").arg(name));
        m_langProposalAcceptBtn->setText(tr("Usa %1").arg(name));
        m_langProposalBar->show();
    } else {
        m_langProposalBar->hide();
    }
}

void NotificationBanners::setTrustBannerVisible(bool visible) { m_trustBar->setVisible(visible); }

void NotificationBanners::showToolWarning(const QString &message)
{
    m_toolWarningLabel->setText(message);
    m_toolWarningBar->show();
}

void NotificationBanners::hideToolWarning() { m_toolWarningBar->hide(); }

void NotificationBanners::applyTheme()
{
    const ThemePalette &p = ThemeManager::instance().palette();
    const QString bannerCss =
        QStringLiteral("background: %1; color: %2; border-bottom: 1px solid %3;")
            .arg(p.infoBannerBg.name(), p.infoBannerFg.name(), p.infoBannerBorder.name());
    for (QWidget *w : {m_trustBar, m_conflictBar, m_toolWarningBar, m_langProposalBar, m_encodingBar, m_draftErrorBar})
        w->setStyleSheet(bannerCss);
}
