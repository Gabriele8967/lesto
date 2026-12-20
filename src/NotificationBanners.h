#pragma once

#include "DocumentController.h"

#include <QLabel>
#include <QToolButton>
#include <QWidget>

// Pannello verticale contenente tutti i banner contestuali della finestra principale
// (fiducia progetto, conflitto su disco, strumento mancante, proposta linguaggio,
// errore caricamento/codifica e errore persistenza bozza autosalvataggio).
class NotificationBanners : public QWidget {
    Q_OBJECT
public:
    explicit NotificationBanners(QWidget *parent = nullptr);

    void updateForDocument(const DocumentRecord *d, bool isScratchProject, bool isProjectTrusted);
    void setTrustBannerVisible(bool visible);
    void showToolWarning(const QString &message);
    void hideToolWarning();
    void applyTheme();

signals:
    void enableTrustRequested();
    void compareExternalRequested();
    void reloadFromDiskRequested();
    void dismissConflictRequested();
    void configureToolRequested();
    void acceptLanguageProposalRequested();
    void dismissLanguageProposalRequested();
    void reopenEncodingRequested(TextEncoding enc);
    void retryDraftSaveRequested();

private:
    QWidget *m_trustBar = nullptr;
    QLabel *m_trustLabel = nullptr;

    QWidget *m_conflictBar = nullptr;
    QLabel *m_conflictLabel = nullptr;

    QWidget *m_toolWarningBar = nullptr;
    QLabel *m_toolWarningLabel = nullptr;

    QWidget *m_langProposalBar = nullptr;
    QLabel *m_langProposalLabel = nullptr;
    QToolButton *m_langProposalAcceptBtn = nullptr;

    QWidget *m_encodingBar = nullptr;
    QLabel *m_encodingLabel = nullptr;
    QToolButton *m_reopenWin1252Btn = nullptr;
    QToolButton *m_reopenLatin1Btn = nullptr;

    QWidget *m_draftErrorBar = nullptr;
    QLabel *m_draftErrorLabel = nullptr;
};
