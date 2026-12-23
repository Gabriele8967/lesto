#pragma once

#include <QIcon>

class QAbstractButton;
class QLineEdit;

// Icone vettoriali di Lesto: un solo stile (griglia 16 px, tratto 1,5, estremi arrotondati),
// colorate dalla palette del tema. Sostituiscono i caratteri Unicode usati come icone.
namespace Icons {

enum class Id {
    Close,
    ChevronDown,
    ChevronRight,
    ChevronUp,
    ArrowUp,
    ArrowDown,
    Refresh,
    Plus,
    Folder,
    File,
    Branch,
    Check,
    Sidebar,
    PopOut,
    TabView,
};

enum class Tone { Muted, Normal, Accent };

// Icona colorata per il tema corrente (memorizzata: nessun costo dopo la prima volta).
QIcon icon(Id id, Tone tone = Tone::Muted);

// Assegna l'icona al pulsante e la ricolora da sola quando cambia il tema.
void bind(QAbstractButton *button, Id id, Tone tone = Tone::Muted);

// Sostituisce l'icona di sistema del pulsante "svuota" di un campo con quella neutra di Lesto.
void bindClearButton(QLineEdit *edit);

} // namespace Icons
