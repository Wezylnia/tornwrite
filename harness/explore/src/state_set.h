#ifndef EXPLORE_STATE_SET_H
#define EXPLORE_STATE_SET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <explore/explore.h>
#include <scan/scan.h>

/* A set of checkpoint states, each identified by a 64-bit key. */
struct explore_state_set;

/* Creates an empty set. Clears `set_out` on failure. Returns INVALID_ARGUMENT for a NULL output and
 * NO_MEMORY on allocation failure. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_state_set_create(struct explore_state_set **set_out);

/* Releases a set. Accepts NULL. */
void explore_state_set_destroy(struct explore_state_set *set);

/* Adds `key` and sets `*inserted_out` to true when the key was not in the set. Returns
 * INVALID_ARGUMENT for a NULL set or output, and NO_MEMORY when the set cannot grow. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_state_set_insert(struct explore_state_set *set, uint64_t key, bool *inserted_out);

/* Returns the number of keys in the set. */
size_t explore_state_set_count(const struct explore_state_set *set);

/* Returns the 64-bit FNV-1a key of a checkpoint state: the flash digest, the digest of the values
 * that the first instance returned for every key of the case, the presence flag of the workload
 * key's value, its length, and its bytes. An absent value contributes no value bytes. */
uint64_t explore_state_key(uint64_t flash_digest, uint64_t first_values_digest, bool present,
                           const uint8_t *value, size_t value_length);

#endif
