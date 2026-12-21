#include "DocumentDialogs.h"

#include "DiffView.h"
#include "ItalianDialogs.h"
#include "LanguageProfile.h"
#include "LatexEditor.h"

#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

bool DocumentDialogs::saveInteractive(QWidget *parent, DocumentController *docs, DocumentId id,
                                      const QString &projectDir, bool saveAs, const Hooks &hooks,
                                      QString *statusMessageOut)
{
    DocumentRecord *d = docs ? docs->record(id) : nullptr;
    if (!d || !d->editor)
        return false;

    if (d->loadState != LoadState::Ready) {
        if (statusMessageOut)
            *statusMessageOut = QObject::tr("Impossibile salvare: caricamento del file non riuscito o ancora in corso.");
        return false;
    }
    if (d->decodeLossy) {
        if (statusMessageOut)
            *statusMessageOut = QObject::tr(
                "File con byte non UTF-8: scegli una codifica nella barra superiore prima di salvare.");
        return false;
    }

    QString explicitPath;
    bool allowOverwrite = false;
    if (saveAs || d->filePath.isEmpty()) {
        const LanguageProfile *prof = LanguageRegistry::instance().findById(d->languageId);
        const QString defExt = (prof && !prof->defaultExtension.isEmpty()) ? prof->defaultExtension : QStringLiteral(".txt");
        const QString baseDir = !d->filePath.isEmpty() ? QFileInfo(d->filePath).absolutePath()
                                : (!projectDir.isEmpty() ? projectDir : QDir::currentPath());
        const QString suggested = QDir(baseDir).filePath(QStringLiteral("senza_nome") + defExt);
        const QString picked = hooks.saveAsPick
                                   ? hooks.saveAsPick(suggested)
                                   : QFileDialog::getSaveFileName(parent, QObject::tr("Salva file"), suggested);
        if (picked.isEmpty())
            return false;
        explicitPath = DocumentController::appendDefaultExtensionIfMissing(picked, d->languageId);
        // #2: se aggiungendo l'estensione il percorso finale coincide con un file esistente,
        // chiedi conferma esplicita (QFileDialog ha controllato solo `picked`).
        if (explicitPath != picked && QFileInfo::exists(explicitPath)) {
            const bool confirmed =
                hooks.saveAsConfirmOverwrite
                    ? hooks.saveAsConfirmOverwrite(explicitPath)
                    : ItalianDialogs::askConfirm(
                          parent, QObject::tr("Sovrascrivere il file?"),
                          QObject::tr("Il file «%1» esiste già. Vuoi sovrascriverlo?")
                              .arg(QFileInfo(explicitPath).fileName()),
                          QObject::tr("Sovrascrivi"));
            if (!confirmed)
                return false;
        }
        allowOverwrite = true;
    }

    auto res = docs->save(id, explicitPath, std::nullopt, allowOverwrite);
    if (res.needsConflictPrompt) {
        compareExternalChange(parent, docs, id, hooks, statusMessageOut);
        return false;
    }
    if (res.needsSaveAs) {
        // #11: file esistente non rileggibile -> informa e offri Salva con nome
        if (!saveAs && ItalianDialogs::askConfirm(parent, QObject::tr("Verifica non riuscita"), res.error,
                                                  QObject::tr("Salva con nome…"))) {
            return saveInteractive(parent, docs, id, projectDir, true, hooks, statusMessageOut);
        }
        if (statusMessageOut)
            *statusMessageOut = res.error;
        return false;
    }
    if (res.needsEncodingChoice) {
        if (ItalianDialogs::askConfirm(parent, QObject::tr("Caratteri non rappresentabili"),
                                       res.error + QStringLiteral("\n") + QObject::tr("Vuoi salvare invece in UTF-8?"),
                                       QObject::tr("Salva in UTF-8"))) {
            docs->setBufferEncoding(id, TextEncoding::Utf8, false);
            res = docs->save(id, explicitPath, std::nullopt, allowOverwrite);
        } else {
            return false;
        }
    }
    if (!res.ok) {
        if (!res.error.isEmpty())
            QMessageBox::warning(parent, QObject::tr("Salvataggio non riuscito"), res.error);
        return false;
    }
    return true;
}

void DocumentDialogs::compareExternalChange(QWidget *parent, DocumentController *docs, DocumentId id,
                                            const Hooks &hooks, QString *statusMessageOut)
{
    DocumentRecord *d = docs ? docs->record(id) : nullptr;
    if (!d || !d->editor || d->filePath.isEmpty())
        return;

    DiskVersion shownDisk;
    const bool hasDisk = DiskVersion::readFromFile(d->filePath, shownDisk);
    const QString diskText = hasDisk ? docs->decodeDiskBytesForDiff(id, shownDisk.rawBytes) : QString();
    const QString bufText = d->editor->text();

    int choice = 0;
    if (hooks.conflictAction) {
        choice = hooks.conflictAction(diskText, bufText);
    } else {
        QDialog dlg(parent);
        dlg.setWindowTitle(QObject::tr("Confronto modifiche — %1").arg(QFileInfo(d->filePath).fileName()));
        dlg.resize(820, 560);
        auto *vl = new QVBoxLayout(&dlg);
        vl->addWidget(
            new QLabel(QObject::tr("Differenze tra la versione su disco (-) e la tua copia nell'editor (+):")));
        auto *diff = new DiffView;
        diff->setTextComparison(QObject::tr("Versione su disco"), diskText, QObject::tr("Tua bozza nell'editor"),
                                bufText);
        vl->addWidget(diff, 1);

        auto *row = new QHBoxLayout;
        auto *reloadBtn = new QPushButton(QObject::tr("Ricarica dal disco"));
        auto *overwriteBtn = new QPushButton(QObject::tr("Sovrascrivi con la mia bozza"));
        overwriteBtn->setProperty("primary", true);
        auto *cancelBtn = new QPushButton(QObject::tr("Annulla"));
        row->addStretch();
        row->addWidget(reloadBtn);
        row->addWidget(overwriteBtn);
        row->addWidget(cancelBtn);
        vl->addLayout(row);

        QObject::connect(reloadBtn, &QPushButton::clicked, &dlg, [&] {
            choice = 1;
            dlg.accept();
        });
        QObject::connect(overwriteBtn, &QPushButton::clicked, &dlg, [&] {
            choice = 2;
            dlg.accept();
        });
        QObject::connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
        if (dlg.exec() != QDialog::Accepted)
            choice = 0;
    }

    if (choice == 1) {
        docs->reloadFromDisk(id);
    } else if (choice == 2) {
        const auto res = docs->save(id, {}, hasDisk ? std::optional<DiskVersion>(shownDisk) : std::nullopt, false);
        if (res.needsConflictPrompt) {
            if (statusMessageOut)
                *statusMessageOut = QObject::tr(
                    "Il file è cambiato di nuovo sul disco: confronta la nuova versione.");
            compareExternalChange(parent, docs, id, hooks, statusMessageOut);
        } else if (!res.ok && !res.error.isEmpty()) {
            QMessageBox::warning(parent, QObject::tr("Salvataggio non riuscito"), res.error);
        }
    }
}

bool DocumentDialogs::reopenWithEncodingInteractive(QWidget *parent, DocumentController *docs, DocumentId id,
                                                    TextEncoding enc, const Hooks &hooks)
{
    DocumentRecord *d = docs ? docs->record(id) : nullptr;
    if (!d || !d->editor || d->filePath.isEmpty())
        return false;

    // N2 (c2.sh): nessuna riapertura di codifica scarta MAI modifiche/bozze senza conferma esplicita!
    bool discardConfirmed = false;
    if (d->editor->isModified() || d->hasRecoveredDraft) {
        if (hooks.confirmEncodingDiscard) {
            discardConfirmed = hooks.confirmEncodingDiscard();
        } else {
            discardConfirmed = ItalianDialogs::askConfirm(
                parent, QObject::tr("Scartare le modifiche non salvate?"),
                QObject::tr("Riaprire «%1» dal disco in %2 sostituirà il testo modificato nell'editor.\nVuoi continuare?")
                    .arg(QFileInfo(d->filePath).fileName(), DocumentController::encodingLabel(enc, false)),
                QObject::tr("Riapri dal disco"));
        }
        if (!discardConfirmed)
            return false;
    }

    return docs->reopenWithEncoding(id, enc, discardConfirmed);
}

bool DocumentDialogs::confirmCloseDocument(QWidget *parent, DocumentController *docs, DocumentId id,
                                           const QString &displayName, const std::function<bool(DocumentId)> &saveCb,
                                           bool beforeQuit, const Hooks &hooks)
{
    DocumentRecord *d = docs ? docs->record(id) : nullptr;
    if (!d || !d->editor || !d->editor->isModified())
        return true;

    const QString name = d->filePath.isEmpty() ? displayName : QFileInfo(d->filePath).fileName();
    if (hooks.closeConfirmChoice) {
        const int c = hooks.closeConfirmChoice(id, name);
        if (c == 0)
            return false;
        if (c == 1)
            return saveCb && saveCb(id);
        return true;
    }
    const QString prompt = beforeQuit ? QObject::tr("Salvare le modifiche a %1 prima di uscire?").arg(name)
                                      : QObject::tr("Salvare le modifiche a %1?").arg(name);
    const auto ans = ItalianDialogs::askSaveDiscardCancel(parent, QObject::tr("Modifiche non salvate"), prompt);
    if (ans == ItalianDialogs::SaveChoice::Cancel)
        return false;
    if (ans == ItalianDialogs::SaveChoice::Save)
        return saveCb && saveCb(id);
    return true;
}

bool DocumentDialogs::askProjectTrust(QWidget *parent, const QString &projectDir)
{
    return ItalianDialogs::askConfirm(
        parent, QObject::tr("Abilita strumenti del progetto"),
        QObject::tr("Questo progetto è aperto in sola modifica.\nAbilitare compilazione, esecuzione e server LSP per «%1»?")
            .arg(QDir(projectDir).dirName()),
        QObject::tr("Abilita"));
}
