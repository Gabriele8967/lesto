#pragma once

#include <QDialogButtonBox>
#include <QMessageBox>
#include <QPushButton>
#include <QString>

// Helper per garantire pulsanti sempre in italiano anche su sistemi senza qt6-translations-l10n.
namespace ItalianDialogs {

enum class SaveChoice { Save, Discard, Cancel };

inline SaveChoice askSaveDiscardCancel(QWidget *parent, const QString &title, const QString &text,
                                       const QString &discardLabel = QObject::tr("Chiudi senza salvare"))
{
    QMessageBox box(QMessageBox::Question, title, text, QMessageBox::NoButton, parent);
    QPushButton *saveBtn = box.addButton(QObject::tr("Salva"), QMessageBox::AcceptRole);
    QPushButton *discardBtn = box.addButton(discardLabel, QMessageBox::DestructiveRole);
    QPushButton *cancelBtn = box.addButton(QObject::tr("Annulla"), QMessageBox::RejectRole);
    box.setDefaultButton(saveBtn);
    box.setEscapeButton(cancelBtn);
    box.exec();
    if (box.clickedButton() == saveBtn)
        return SaveChoice::Save;
    if (box.clickedButton() == discardBtn)
        return SaveChoice::Discard;
    return SaveChoice::Cancel;
}

inline bool askConfirm(QWidget *parent, const QString &title, const QString &text,
                       const QString &confirmLabel = QObject::tr("Sì"),
                       bool isWarning = false, bool defaultCancel = false)
{
    QMessageBox box(isWarning ? QMessageBox::Warning : QMessageBox::Question, title, text, QMessageBox::NoButton, parent);
    QPushButton *okBtn = box.addButton(confirmLabel, isWarning ? QMessageBox::DestructiveRole : QMessageBox::AcceptRole);
    QPushButton *cancelBtn = box.addButton(QObject::tr("Annulla"), QMessageBox::RejectRole);
    box.setDefaultButton(defaultCancel ? cancelBtn : okBtn);
    box.setEscapeButton(cancelBtn);
    box.exec();
    return box.clickedButton() == okBtn;
}

inline void localizeButtonBox(QDialogButtonBox *bb)
{
    if (!bb)
        return;
    if (auto *b = bb->button(QDialogButtonBox::Ok))
        b->setText(QObject::tr("OK"));
    if (auto *b = bb->button(QDialogButtonBox::Cancel))
        b->setText(QObject::tr("Annulla"));
    if (auto *b = bb->button(QDialogButtonBox::Save))
        b->setText(QObject::tr("Salva"));
    if (auto *b = bb->button(QDialogButtonBox::Close))
        b->setText(QObject::tr("Chiudi"));
    if (auto *b = bb->button(QDialogButtonBox::Yes))
        b->setText(QObject::tr("Sì"));
    if (auto *b = bb->button(QDialogButtonBox::No))
        b->setText(QObject::tr("No"));
}

} // namespace ItalianDialogs
