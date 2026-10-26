/* Allocation counters for the host measurement of a library's heap. See heap_wrap.h for the
 * contract. */

#include "heap_wrap.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Bytes in front of each block: the requested size, then the attribution flag, one size_t each. */
#define FOOTPRINT_HEADER_BYTES 16U

/* The linker's --wrap option names the forwards and the wrappers, so these names are fixed. */
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void __real_free(void *pointer);

/* The counters are file scope because the allocator functions take no context argument. This file
 * is host measurement code, and no engine code calls it. */
static size_t live_bytes;
static size_t live_allocations;
static size_t peak_bytes;
static size_t peak_allocations;
static size_t attributed_live_bytes;
static size_t attributed_live_allocations;
static size_t attributed_peak_bytes;
static size_t attributed_peak_allocations;
static size_t scope_depth;

static void record_allocation(size_t size_bytes, bool attributed)
{
    live_bytes += size_bytes;
    live_allocations += 1U;
    if (live_bytes > peak_bytes) {
        peak_bytes = live_bytes;
    }
    if (live_allocations > peak_allocations) {
        peak_allocations = live_allocations;
    }
    if (attributed) {
        attributed_live_bytes += size_bytes;
        attributed_live_allocations += 1U;
        if (attributed_live_bytes > attributed_peak_bytes) {
            attributed_peak_bytes = attributed_live_bytes;
        }
        if (attributed_live_allocations > attributed_peak_allocations) {
            attributed_peak_allocations = attributed_live_allocations;
        }
    }
}

static void record_release(size_t size_bytes, bool attributed)
{
    live_bytes -= size_bytes;
    live_allocations -= 1U;
    if (attributed) {
        attributed_live_bytes -= size_bytes;
        attributed_live_allocations -= 1U;
    }
}

static void store_header(unsigned char *raw, size_t size_bytes, bool attributed)
{
    size_t flag = attributed ? 1U : 0U;

    memcpy(raw, &size_bytes, sizeof size_bytes);
    memcpy(raw + sizeof size_bytes, &flag, sizeof flag);
}

static size_t size_of_block(const void *pointer)
{
    size_t size_bytes;

    memcpy(&size_bytes, (const unsigned char *)pointer - FOOTPRINT_HEADER_BYTES, sizeof size_bytes);
    return size_bytes;
}

static bool attributed_block(const void *pointer)
{
    size_t flag;

    memcpy(&flag, (const unsigned char *)pointer - FOOTPRINT_HEADER_BYTES + sizeof flag,
           sizeof flag);
    return flag != 0U;
}

static void *allocate_block(size_t size_bytes, bool zeroed)
{
    unsigned char *raw;
    bool attributed = scope_depth > 0U;

    if (size_bytes > SIZE_MAX - FOOTPRINT_HEADER_BYTES) {
        return NULL;
    }
    if (zeroed) {
        raw = __real_calloc(1U, size_bytes + FOOTPRINT_HEADER_BYTES);
    } else {
        raw = __real_malloc(size_bytes + FOOTPRINT_HEADER_BYTES);
    }
    if (raw == NULL) {
        return NULL;
    }
    store_header(raw, size_bytes, attributed);
    record_allocation(size_bytes, attributed);
    return raw + FOOTPRINT_HEADER_BYTES;
}

void footprint_heap_reset(void)
{
    peak_bytes = live_bytes;
    peak_allocations = live_allocations;
    attributed_peak_bytes = attributed_live_bytes;
    attributed_peak_allocations = attributed_live_allocations;
}

size_t footprint_heap_peak_bytes(void)
{
    return peak_bytes;
}

size_t footprint_heap_peak_allocations(void)
{
    return peak_allocations;
}

void footprint_heap_enter(void)
{
    scope_depth += 1U;
}

void footprint_heap_leave(void)
{
    if (scope_depth > 0U) {
        scope_depth -= 1U;
    }
}

size_t footprint_heap_attributed_peak_bytes(void)
{
    return attributed_peak_bytes;
}

size_t footprint_heap_attributed_peak_allocations(void)
{
    return attributed_peak_allocations;
}

void *__wrap_malloc(size_t size)
{
    return allocate_block(size, false);
}

void *__wrap_calloc(size_t count, size_t size)
{
    if (count != 0U && size > SIZE_MAX / count) {
        return NULL;
    }
    return allocate_block(count * size, true);
}

void *__wrap_realloc(void *pointer, size_t size)
{
    void *grown;
    size_t old_size;

    if (pointer == NULL) {
        return allocate_block(size, false);
    }
    if (size == 0U) {
        __wrap_free(pointer);
        return NULL;
    }
    grown = allocate_block(size, false);
    if (grown == NULL) {
        return NULL;
    }
    old_size = size_of_block(pointer);
    memcpy(grown, pointer, old_size < size ? old_size : size);
    __wrap_free(pointer);
    return grown;
}

void __wrap_free(void *pointer)
{
    if (pointer == NULL) {
        return;
    }
    record_release(size_of_block(pointer), attributed_block(pointer));
    __real_free((unsigned char *)pointer - FOOTPRINT_HEADER_BYTES);
}

void *__wrap__Znwm(size_t size)
{
    return allocate_block(size, false);
}

void *__wrap__Znam(size_t size)
{
    return allocate_block(size, false);
}

void __wrap__ZdlPv(void *pointer)
{
    __wrap_free(pointer);
}

void __wrap__ZdaPv(void *pointer)
{
    __wrap_free(pointer);
}

void *__wrap__ZnwmRKSt9nothrow_t(size_t size, const void *nothrow_tag)
{
    (void)nothrow_tag; /* the tag only selects the overload */
    return allocate_block(size, false);
}

void *__wrap__ZnamRKSt9nothrow_t(size_t size, const void *nothrow_tag)
{
    (void)nothrow_tag; /* the tag only selects the overload */
    return allocate_block(size, false);
}

void __wrap__ZdlPvm(void *pointer, size_t size)
{
    (void)size; /* the block header holds the size that is released */
    __wrap_free(pointer);
}

void __wrap__ZdaPvm(void *pointer, size_t size)
{
    (void)size; /* the block header holds the size that is released */
    __wrap_free(pointer);
}
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
