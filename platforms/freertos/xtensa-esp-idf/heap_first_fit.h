#ifndef FREERTOS_XTENSA_ESP_IDF_HEAP_FIRST_FIT_H
#define FREERTOS_XTENSA_ESP_IDF_HEAP_FIRST_FIT_H

#include <stddef.h>
#include <stdint.h>

/* A first-fit allocator over one region of memory, with no dependency on the RTOS. The free blocks
 * are kept in address order and merged when they touch. Every block starts with a header of
 * HEAP_FIRST_FIT_HEADER_BYTES, and every pointer that it returns is aligned to
 * HEAP_FIRST_FIT_ALIGN_BYTES. A free block keeps its link to the next free block in its payload. */

#define HEAP_FIRST_FIT_ALIGN_BYTES     8U
#define HEAP_FIRST_FIT_HEADER_BYTES    8U
#define HEAP_FIRST_FIT_MIN_BLOCK_BYTES 16U

enum heap_first_fit_status {
    HEAP_FIRST_FIT_OK = 0,
    HEAP_FIRST_FIT_ERROR_REGION_TOO_SMALL = -1,
    HEAP_FIRST_FIT_ERROR_BAD_POINTER = -2,
    HEAP_FIRST_FIT_ERROR_REGION_TOO_LARGE = -3,
};

struct heap_first_fit_block;

/* The state of one heap: the free list and the byte counts. The caller allocates it. */
struct heap_first_fit {
    struct heap_first_fit_block *free_list;
    uintptr_t region_start;
    uintptr_t region_end;
    size_t free_bytes;
    size_t minimum_free_bytes;
};

/* Sets up the heap over the region of region_bytes bytes at region_start. The region starts at the
 * first aligned address and ends at the last aligned address that it holds. Returns
 * HEAP_FIRST_FIT_ERROR_REGION_TOO_LARGE when region_bytes is above UINT32_MAX or the region runs
 * past the end of the address space, and HEAP_FIRST_FIT_ERROR_REGION_TOO_SMALL when the aligned
 * region holds less than HEAP_FIRST_FIT_MIN_BLOCK_BYTES. Heap is set up only when the status is OK.
 */
enum heap_first_fit_status heap_first_fit_init(struct heap_first_fit *heap, void *region_start,
                                               size_t region_bytes);

/* Returns a pointer to at least size_bytes bytes, aligned to HEAP_FIRST_FIT_ALIGN_BYTES, or NULL
 * when size_bytes is zero, when the request overflows, or when no free block holds it. */
void *heap_first_fit_allocate(struct heap_first_fit *heap, size_t size_bytes);

/* Returns a block that heap_first_fit_allocate gave out. A NULL pointer is a no-op. Returns
 * HEAP_FIRST_FIT_ERROR_BAD_POINTER, changing nothing, when the pointer is outside the region, is
 * not aligned as a block is, or names a block that is not allocated. */
enum heap_first_fit_status heap_first_fit_free(struct heap_first_fit *heap, void *pointer);

/* The bytes of free blocks now, and the least that the free blocks held since the heap was set up.
 */
size_t heap_first_fit_free_bytes(const struct heap_first_fit *heap);
size_t heap_first_fit_minimum_free_bytes(const struct heap_first_fit *heap);

#endif /* FREERTOS_XTENSA_ESP_IDF_HEAP_FIRST_FIT_H */
