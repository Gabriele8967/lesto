#pragma once

namespace MemoryTrim {

// All'avvio: le pagine PDF (diversi MB l'una) tornano al sistema appena liberate invece di restare nel processo.
void tuneAllocator();

// Restituisce al sistema la memoria già liberata che l'allocatore trattiene. Da chiamare solo a riposo.
void releaseUnused();

} // namespace MemoryTrim
