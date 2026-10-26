/* Allocation counters for the host measurement of a library's heap. See heap_wrap.h for the
 * contract. */

#include "heap_wrap.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Bytes in front of each block that record its requested size. */
#define FOOTPRINT_HEADER_BYTES 16U

/* The linker's --wrap option names the wrappers and their forwards, so these names are fixed. */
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

static void record_allocation(size_t size_bytes)
{
    live_bytes += size_bytes;
    live_allocations += 1U;
    if (live_bytes > peak_bytes) {
        peak_bytes = live_bytes;
    }
    if (live_allocations > peak_allocations) {
        peak_allocations = live_allocations;
    }
}

static void record_release(size_t size_bytes)
{
    live_bytes -= size_bytes;
    live_allocations -= 1U;
}

static size_t size_of_block(const void *pointer)
{
    size_t size_bytes;

    memcpy(&size_bytes, (const unsigned char *)pointer - FOOTPRINT_HEADER_BYTES, sizeof size_bytes);
    return size_bytes;
}

static void *allocate_block(size_t size_bytes, bool zeroed)
{
    unsigned char *raw;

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
    memcpy(raw, &size_bytes, sizeof size_bytes);
    record_allocation(size_bytes);
    return raw + FOOTPRINT_HEADER_BYTES;
}

void footprint_heap_reset(void)
{
    peak_bytes = live_bytes;
    peak_allocations = live_allocations;
}

size_t footprint_heap_peak_bytes(void)
{
    return peak_bytes;
}

size_t footprint_heap_peak_allocations(void)
{
    return peak_allocations;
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
    record_release(size_of_block(pointer));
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
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
