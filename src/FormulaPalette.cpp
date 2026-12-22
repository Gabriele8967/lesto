#include "FormulaPalette.h"

#include "FormulaLibrary.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

FormulaPalette::FormulaPalette(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Inserisci formula"));
    resize(760, 480);
    auto *l = new QVBoxLayout(this);
    m_input = new QLineEdit;
    m_input->setPlaceholderText(tr("Cerca: pumping, rice, pila, gerarchia, npcompleto…"));
    m_input->installEventFilter(this);
    connect(m_input, &QLineEdit::textChanged, this, &FormulaPalette::refresh);
    l->addWidget(m_input);

    m_list = new QListWidget;
    m_list->setUniformItemSizes(true);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setTextElideMode(Qt::ElideRight);
    connect(m_list, &QListWidget::itemActivated, this, [this] { acceptCurrent(); });
    connect(m_list, &QListWidget::itemClicked, this, [this] { acceptCurrent(); });
    l->addWidget(m_list, 1);

    auto *bottom = new QHBoxLayout;
    bottom->addWidget(new QLabel(tr("Invio inserisce · nel testo basta \\nome, poi Tab")), 1);
    auto *mine = new QPushButton(tr("Le mie formule…"));
    mine->setAutoDefault(false);
    connect(mine, &QPushButton::clicked, this, [this] {
        reject();
        emit editUserFormulasRequested();
    });
    bottom->addWidget(mine);
    l->addLayout(bottom);
}

void FormulaPalette::openPalette()
{
    FormulaLibrary::instance().reload();
    m_input->clear();
    refresh();
    show();
    raise();
    activateWindow();
    m_input->setFocus();
}

void FormulaPalette::refresh()
{
    m_shown = FormulaLibrary::instance().search(m_input->text());
    m_list->setUpdatesEnabled(false);
    m_list->clear();
    for (const CompletionEntry *e : m_shown) {
        auto *it = new QListWidgetItem(e->trigger + QStringLiteral("   ") + e->detail + QStringLiteral("   ") +
                                       prettyMath(e->snippet));
        it->setToolTip(e->section + '\n' + prettyMath(e->snippet));
        m_list->addItem(it);
    }
    m_list->setCurrentRow(0);
    m_list->setUpdatesEnabled(true);
}

void FormulaPalette::acceptCurrent()
{
    const int row = m_list->currentRow();
    if (row < 0 || row >= int(m_shown.size()))
        return;
    const CompletionEntry chosen = *m_shown[row];
    accept();
    emit formulaChosen(chosen);
}

bool FormulaPalette::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_input && e->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(e)->key();
        const int n = m_list->count();
        const int step = key == Qt::Key_Down ? 1 : key == Qt::Key_Up ? -1 : key == Qt::Key_PageDown ? 10
                         : key == Qt::Key_PageUp ? -10 : 0;
        if (step != 0 && n > 0) {
            m_list->setCurrentRow(qBound(0, m_list->currentRow() + step, n - 1));
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Tab) {
            acceptCurrent();
            return true;
        }
    }
    return QDialog::eventFilter(obj, e);
}
