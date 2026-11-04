#include "heap_first_fit.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The state word of a block. The two values differ in most bits, so a pointer to a block that is
 * not allocated is refused. */
#define HEAP_BLOCK_STATE_FREE      0xF4EEB10CU
#define HEAP_BLOCK_STATE_ALLOCATED 0xA110CA7EU

/* The header of every block. The fields are 32-bit on every target, so the header has the same size
 * on the host and on the board. */
struct heap_first_fit_block {
    uint32_t size_bytes;
    uint32_t state;
};

_Static_assert(sizeof(struct heap_first_fit_block) <= HEAP_FIRST_FIT_HEADER_BYTES,
               "the block header fits in the header size");

static uintptr_t align_up(uintptr_t value)
{
    return (value + (HEAP_FIRST_FIT_ALIGN_BYTES - 1U)) &
           ~(uintptr_t)(HEAP_FIRST_FIT_ALIGN_BYTES - 1U);
}

static uintptr_t align_down(uintptr_t value)
{
    return value & ~(uintptr_t)(HEAP_FIRST_FIT_ALIGN_BYTES - 1U);
}

/* Returns true when the value has a bit above the low 32. The shift is split in two, so that the
 * test compiles without a constant comparison on targets where a size has 32 bits. */
static bool above_uint32_range(uint64_t value)
{
    return ((value >> 16U) >> 16U) != 0U;
}

static uintptr_t block_end(const struct heap_first_fit_block *block)
{
    return (uintptr_t)block + block->size_bytes;
}

/* A free block keeps the pointer to the next free block in its payload. The pointer is copied, so
 * the payload is not accessed through a pointer type. */
static struct heap_first_fit_block *next_free_block(const struct heap_first_fit_block *block)
{
    struct heap_first_fit_block *next;

    memcpy((void *)&next, (const uint8_t *)block + HEAP_FIRST_FIT_HEADER_BYTES,
           sizeof(struct heap_first_fit_block *));
    return next;
}

static void set_next_free_block(struct heap_first_fit_block *owner,
                                const struct heap_first_fit_block *successor)
{
    memcpy((uint8_t *)owner + HEAP_FIRST_FIT_HEADER_BYTES, (const void *)&successor,
           sizeof(struct heap_first_fit_block *));
}

/* Takes the first free block that holds the request and splits off the rest of it as a free block
 * when the rest holds a block of its own. */
static struct heap_first_fit_block *take_block(struct heap_first_fit *heap, uint32_t needed_bytes)
{
    struct heap_first_fit_block *previous = NULL;
    struct heap_first_fit_block *block = heap->free_list;
    struct heap_first_fit_block *successor;

    while ((block != NULL) && (block->size_bytes < needed_bytes)) {
        previous = block;
        block = next_free_block(block);
    }
    if (block == NULL) {
        return NULL;
    }
    successor = next_free_block(block);
    if ((block->size_bytes - needed_bytes) >= HEAP_FIRST_FIT_MIN_BLOCK_BYTES) {
        struct heap_first_fit_block *rest =
            (struct heap_first_fit_block *)((uint8_t *)block + needed_bytes);

        rest->size_bytes = block->size_bytes - needed_bytes;
        rest->state = HEAP_BLOCK_STATE_FREE;
        set_next_free_block(rest, successor);
        successor = rest;
        block->size_bytes = needed_bytes;
    }
    if (previous == NULL) {
        heap->free_list = successor;
    } else {
        set_next_free_block(previous, successor);
    }
    block->state = HEAP_BLOCK_STATE_ALLOCATED;
    heap->free_bytes -= block->size_bytes;
    if (heap->free_bytes < heap->minimum_free_bytes) {
        heap->minimum_free_bytes = heap->free_bytes;
    }
    return block;
}

/* Inserts a free block in address order and merges it with the free blocks that touch it. */
static void give_block(struct heap_first_fit *heap, struct heap_first_fit_block *block)
{
    struct heap_first_fit_block *previous = NULL;
    struct heap_first_fit_block *next = heap->free_list;

    while ((next != NULL) && ((uintptr_t)next < (uintptr_t)block)) {
        previous = next;
        next = next_free_block(next);
    }
    set_next_free_block(block, next);
    if (previous == NULL) {
        heap->free_list = block;
    } else {
        set_next_free_block(previous, block);
    }
    if ((next != NULL) && (block_end(block) == (uintptr_t)next)) {
        block->size_bytes += next->size_bytes;
        set_next_free_block(block, next_free_block(next));
    }
    if ((previous != NULL) && (block_end(previous) == (uintptr_t)block)) {
        previous->size_bytes += block->size_bytes;
        set_next_free_block(previous, next_free_block(block));
    }
}

enum heap_first_fit_status heap_first_fit_init(struct heap_first_fit *heap, void *region_start,
                                               size_t region_bytes)
{
    const uintptr_t start_address = (uintptr_t)region_start;
    uintptr_t block_start;
    uintptr_t end_address;
    struct heap_first_fit_block *block;

    if (above_uint32_range((uint64_t)region_bytes) ||
        (region_bytes > (UINTPTR_MAX - start_address))) {
        return HEAP_FIRST_FIT_ERROR_REGION_TOO_LARGE;
    }
    block_start = align_up(start_address);
    end_address = align_down(start_address + region_bytes);
    if ((end_address < block_start) ||
        ((end_address - block_start) < HEAP_FIRST_FIT_MIN_BLOCK_BYTES)) {
        return HEAP_FIRST_FIT_ERROR_REGION_TOO_SMALL;
    }
    block =
        (struct heap_first_fit_block *)((uint8_t *)region_start + (block_start - start_address));
    block->size_bytes = (uint32_t)(end_address - block_start);
    block->state = HEAP_BLOCK_STATE_FREE;
    set_next_free_block(block, NULL);
    heap->free_list = block;
    heap->region_start = block_start;
    heap->region_end = end_address;
    heap->free_bytes = block->size_bytes;
    heap->minimum_free_bytes = block->size_bytes;
    return HEAP_FIRST_FIT_OK;
}

void *heap_first_fit_allocate(struct heap_first_fit *heap, size_t size_bytes)
{
    uintptr_t needed_bytes;
    struct heap_first_fit_block *block;

    if ((size_bytes == 0U) ||
        (size_bytes > (SIZE_MAX - HEAP_FIRST_FIT_HEADER_BYTES - HEAP_FIRST_FIT_ALIGN_BYTES))) {
        return NULL;
    }
    needed_bytes = align_up(size_bytes + HEAP_FIRST_FIT_HEADER_BYTES);
    if (above_uint32_range((uint64_t)needed_bytes)) {
        return NULL;
    }
    block = take_block(heap, (uint32_t)needed_bytes);
    if (block == NULL) {
        return NULL;
    }
    return (uint8_t *)block + HEAP_FIRST_FIT_HEADER_BYTES;
}

enum heap_first_fit_status heap_first_fit_free(struct heap_first_fit *heap, void *pointer)
{
    const uintptr_t address = (uintptr_t)pointer;
    struct heap_first_fit_block *block;

    if (pointer == NULL) {
        return HEAP_FIRST_FIT_OK;
    }
    if ((address < (heap->region_start + HEAP_FIRST_FIT_HEADER_BYTES)) ||
        (address >= heap->region_end) || ((address % HEAP_FIRST_FIT_ALIGN_BYTES) != 0U)) {
        return HEAP_FIRST_FIT_ERROR_BAD_POINTER;
    }
    block = (struct heap_first_fit_block *)((uint8_t *)pointer - HEAP_FIRST_FIT_HEADER_BYTES);
    if ((block->state != HEAP_BLOCK_STATE_ALLOCATED) || (block_end(block) > heap->region_end)) {
        return HEAP_FIRST_FIT_ERROR_BAD_POINTER;
    }
    heap->free_bytes += block->size_bytes;
    block->state = HEAP_BLOCK_STATE_FREE;
    give_block(heap, block);
    return HEAP_FIRST_FIT_OK;
}

size_t heap_first_fit_free_bytes(const struct heap_first_fit *heap)
{
    return heap->free_bytes;
}

size_t heap_first_fit_minimum_free_bytes(const struct heap_first_fit *heap)
{
    return heap->minimum_free_bytes;
}
