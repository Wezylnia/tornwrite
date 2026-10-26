/* Allocation counters for the host measurement of a library's heap. The link-time wrappers below
 * replace malloc, calloc, realloc, free and the C++ operator new and delete, which the linker
 * routes here with --wrap. They keep the requested bytes and the number of live blocks, and the
 * functions below read the peaks since the last reset. The counts exclude the allocator's own
 * overhead.
 *
 * A scope attributes the blocks that a library allocates. A block that the allocator serves inside
 * a scope is attributed to it, and the attributed counters count only the attributed blocks. */

#ifndef FOOTPRINT_HEAP_WRAP_H
#define FOOTPRINT_HEAP_WRAP_H

#include <stddef.h>

/* Starts a new measurement: the peaks become the bytes and the blocks that are live now, attributed
 * or not. */
void footprint_heap_reset(void);

/* Returns the largest sum of requested bytes of live blocks since the last reset. */
size_t footprint_heap_peak_bytes(void);

/* Returns the largest number of live blocks since the last reset. */
size_t footprint_heap_peak_allocations(void);

/* Opens a scope. The blocks that the allocator serves until the matching footprint_heap_leave are
 * attributed to it. Scopes nest, and a block keeps its attribution until it is released. */
void footprint_heap_enter(void);

/* Closes the innermost scope. Each call matches an earlier call of footprint_heap_enter. */
void footprint_heap_leave(void);

/* Returns the largest sum of requested bytes of live attributed blocks since the last reset. */
size_t footprint_heap_attributed_peak_bytes(void);

/* Returns the largest number of live attributed blocks since the last reset. */
size_t footprint_heap_attributed_peak_allocations(void);

/* The wrappers keep the semantics of the C library and the C++ allocation functions: a request that
 * cannot be served, including a size whose block header overflows, returns NULL and leaves the
 * counters unchanged. The wrappers hold the requested size and the attribution in a header in front
 * of each block, so free and realloc release the right number of bytes. The C++ wrappers cover the
 * plain and the nothrow operator new and the plain and the sized operator delete, of objects and of
 * arrays; a sized delete releases the size held in the header and ignores its size argument. The
 * plain operator new returns NULL on failure, which the measured workloads never reach. */
/* The linker's --wrap option names the wrappers and their forwards, so these names are fixed. */
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
void *__wrap_malloc(size_t size);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *pointer, size_t size);
void __wrap_free(void *pointer);
void *__wrap__Znwm(size_t size);
void *__wrap__Znam(size_t size);
void __wrap__ZdlPv(void *pointer);
void __wrap__ZdaPv(void *pointer);
void *__wrap__ZnwmRKSt9nothrow_t(size_t size, const void *nothrow_tag);
void *__wrap__ZnamRKSt9nothrow_t(size_t size, const void *nothrow_tag);
void __wrap__ZdlPvm(void *pointer, size_t size);
void __wrap__ZdaPvm(void *pointer, size_t size);
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

#endif
