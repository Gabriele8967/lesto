#pragma once

#include "DocumentController.h"

#include <QWidget>
#include <functional>

// Flussi interattivi di conferma e dialogo per DocumentController
// (Salva con nome con conferma sovrascrittura estensione aggiunta, confronto
// modifiche esterne su disco, conferma cambio codifica, fiducia progetto).
class DocumentDialogs {
public:
    struct Hooks {
        std::function<QString(const QString &)> saveAsPick;
        std::function<bool(const QString &)> saveAsConfirmOverwrite;
        std::function<bool()> confirmEncodingDiscard;
        std::function<int(const QString &, const QString &)> conflictAction; // 0=Annulla, 1=Ricarica, 2=Sovrascrivi
    };

    static bool saveInteractive(QWidget *parent, DocumentController *docs, DocumentId id,
                                const QString &projectDir, bool saveAs, const Hooks &hooks,
                                QString *statusMessageOut = nullptr);

    static void compareExternalChange(QWidget *parent, DocumentController *docs, DocumentId id,
                                      const Hooks &hooks, QString *statusMessageOut = nullptr);

    static bool reopenWithEncodingInteractive(QWidget *parent, DocumentController *docs, DocumentId id,
                                              TextEncoding enc, const Hooks &hooks);

    static bool confirmCloseDocument(QWidget *parent, DocumentController *docs, DocumentId id,
                                     const QString &displayName, const std::function<bool(DocumentId)> &saveCb,
                                     bool beforeQuit = false);

    static bool askProjectTrust(QWidget *parent, const QString &projectDir);
};
