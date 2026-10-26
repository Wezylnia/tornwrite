/* Lock functions of the footprint build of ESP-IDF NVS, declared in sys/lock.h. Each function
 * accepts the lock and does nothing, because the footprint build has no threads. The functions are
 * linked into the footprint build and are not counted in any measured size. */

#include "sys/lock.h"

/* The ESP-IDF and newlib lock interface names the type and the functions with a leading underscore,
 * so these names are fixed. */
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
void _lock_acquire(_lock_t *lock)
{
    (void)lock;
}

void _lock_release(_lock_t *lock)
{
    (void)lock;
}

void _lock_close(_lock_t *lock)
{
    (void)lock;
}
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
