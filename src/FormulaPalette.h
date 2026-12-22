#pragma once

#include "CompletionIndex.h"

#include <QDialog>

#include <vector>

class QLineEdit;
class QListWidget;

// «Inserisci formula» (Ctrl+M): elenco completo delle formule pronte con ricerca per parole.
class FormulaPalette : public QDialog {
    Q_OBJECT
public:
    explicit FormulaPalette(QWidget *parent = nullptr);
    void openPalette();

signals:
    void formulaChosen(const CompletionEntry &entry);
    void editUserFormulasRequested();

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    void refresh();
    void acceptCurrent();

    QLineEdit *m_input = nullptr;
    QListWidget *m_list = nullptr;
    std::vector<const CompletionEntry *> m_shown;
};
