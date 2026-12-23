#include "MemoryTrim.h"

#include <cstdlib> // definisce __GLIBC__ su Linux con glibc

#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__GLIBC__)
#include <malloc.h>
#endif

void MemoryTrim::tuneAllocator()
{
#if defined(__GLIBC__)
    // Senza un valore fisso glibc alza la soglia fino a 32 MB dopo la prima immagine liberata: le successive
    // finiscono nell'heap, che si frammenta e non si restringe più.
    mallopt(M_MMAP_THRESHOLD, 1024 * 1024);
    mallopt(M_TRIM_THRESHOLD, 8 * 1024 * 1024);
#endif
}

void MemoryTrim::releaseUnused()
{
#if defined(__APPLE__)
    malloc_zone_pressure_relief(nullptr, 0);
#elif defined(__GLIBC__)
    malloc_trim(0);
#endif
}
