#include "state_set.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define EXPLORE_FNV1A_64_OFFSET_BASIS UINT64_C(0xCBF29CE484222325)
#define EXPLORE_FNV1A_64_PRIME        UINT64_C(0x100000001B3)
#define EXPLORE_BYTE_MASK             0xFFU
#define EXPLORE_BITS_PER_BYTE         8U
#define EXPLORE_WORD_BYTES            8U
#define EXPLORE_INITIAL_CAPACITY      64U

/* The keys are kept in ascending order, so that lookups are binary searches. */
struct explore_state_set {
    uint64_t *keys;
    size_t count;
    size_t capacity;
};

static uint64_t explore_hash_bytes(uint64_t hash, const uint8_t *bytes, size_t length_bytes)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        hash ^= (uint64_t)bytes[index];
        hash *= EXPLORE_FNV1A_64_PRIME;
    }
    return hash;
}

/* Feeds the eight bytes of `word` into the hash, least significant byte first. */
static uint64_t explore_hash_word(uint64_t hash, uint64_t word)
{
    uint8_t bytes[EXPLORE_WORD_BYTES] = {0U};
    for (size_t index = 0U; index < EXPLORE_WORD_BYTES; ++index) {
        bytes[index] = (uint8_t)((word >> (index * EXPLORE_BITS_PER_BYTE)) & EXPLORE_BYTE_MASK);
    }
    return explore_hash_bytes(hash, bytes, EXPLORE_WORD_BYTES);
}

uint64_t explore_state_key(uint64_t flash_digest, uint64_t first_values_digest, bool present,
                           const uint8_t *value, size_t value_length)
{
    const size_t hashed_length = present ? value_length : 0U;
    const uint8_t presence_byte = present ? 1U : 0U;
    uint64_t hash = explore_hash_word(EXPLORE_FNV1A_64_OFFSET_BASIS, flash_digest);
    hash = explore_hash_word(hash, first_values_digest);
    hash = explore_hash_bytes(hash, &presence_byte, 1U);
    hash = explore_hash_word(hash, (uint64_t)hashed_length);
    return explore_hash_bytes(hash, value, hashed_length);
}

enum scan_status explore_state_set_create(struct explore_state_set **set_out)
{
    if (set_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *set_out = NULL;
    struct explore_state_set *set = calloc(1U, sizeof(*set));
    if (set == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    set->keys = malloc(EXPLORE_INITIAL_CAPACITY * sizeof(*set->keys));
    if (set->keys == NULL) {
        free(set);
        return SCAN_STATUS_NO_MEMORY;
    }
    set->capacity = EXPLORE_INITIAL_CAPACITY;
    *set_out = set;
    return SCAN_STATUS_OK;
}

void explore_state_set_destroy(struct explore_state_set *set)
{
    if (set == NULL) {
        return;
    }
    free(set->keys);
    free(set);
}

/* Returns the position of the first key that is not below `key`. */
static size_t explore_lower_bound(const struct explore_state_set *set, uint64_t key)
{
    size_t low = 0U;
    size_t high = set->count;
    while (low < high) {
        const size_t middle = low + ((high - low) / 2U);
        if (set->keys[middle] < key) {
            low = middle + 1U;
        } else {
            high = middle;
        }
    }
    return low;
}

/* Makes room for one more key by doubling the array; a failed growth keeps the set unchanged. */
static enum scan_status explore_reserve_one_key(struct explore_state_set *set)
{
    if (set->count < set->capacity) {
        return SCAN_STATUS_OK;
    }
    if (set->capacity > SIZE_MAX / 2U / sizeof(*set->keys)) {
        return SCAN_STATUS_NO_MEMORY;
    }
    const size_t grown_capacity =
        set->capacity == 0U ? EXPLORE_INITIAL_CAPACITY : set->capacity * 2U;
    uint64_t *grown = realloc(set->keys, grown_capacity * sizeof(*set->keys));
    if (grown == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    set->keys = grown;
    set->capacity = grown_capacity;
    return SCAN_STATUS_OK;
}

enum scan_status explore_state_set_insert(struct explore_state_set *set, uint64_t key,
                                          bool *inserted_out)
{
    if (set == NULL || inserted_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *inserted_out = false;
    const size_t position = explore_lower_bound(set, key);
    if (position < set->count && set->keys[position] == key) {
        return SCAN_STATUS_OK;
    }
    const enum scan_status reserve_status = explore_reserve_one_key(set);
    if (reserve_status != SCAN_STATUS_OK) {
        return reserve_status;
    }
    memmove(&set->keys[position + 1U], &set->keys[position],
            (set->count - position) * sizeof(*set->keys));
    set->keys[position] = key;
    ++set->count;
    *inserted_out = true;
    return SCAN_STATUS_OK;
}

size_t explore_state_set_count(const struct explore_state_set *set)
{
    return set == NULL ? 0U : set->count;
}
