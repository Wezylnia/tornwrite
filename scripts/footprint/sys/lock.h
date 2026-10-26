/* Lock interface of the footprint build of ESP-IDF NVS. The header of the newlib version in the
 * toolchain is the base, because newlib's own headers include it. The names that ESP-IDF uses and
 * newlib does not declare are added here: the lock type _lock_t and the lock functions, which
 * lock_shim.c defines. Those functions do nothing, because the footprint build has no threads. The
 * functions are linked into the footprint build and are not counted in any measured size. */

#include_next <sys/lock.h>

#ifndef FOOTPRINT_SYS_LOCK_H
#define FOOTPRINT_SYS_LOCK_H

#ifdef __cplusplus
extern "C" {
#endif

/* The ESP-IDF and newlib lock interface names the type and the functions with a leading underscore,
 * so these names are fixed. */
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
typedef _LOCK_T _lock_t;

void _lock_acquire(_lock_t *lock);
void _lock_release(_lock_t *lock);
void _lock_close(_lock_t *lock);
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

#ifdef __cplusplus
}
#endif

#endif
