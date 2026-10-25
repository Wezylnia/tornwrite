#ifndef FLASHKV_SRC_ENTRIES_H
#define FLASHKV_SRC_ENTRIES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flashkv/flashkv.h"

/* The live entries of a store, held in RAM sorted by key bytes. The callers check the key lengths,
 * and check that a new key fits in FKV_MAX_KEYS before entries_put adds it. */

/* Compares two keys byte by byte, a shorter key that is a prefix of a longer one sorting first.
 * Returns a negative number, 0 or a positive number when left sorts before, equal to or after
 * right. */
int entries_compare_keys(const uint8_t *left, size_t left_length, const uint8_t *right,
                         size_t right_length);

/* Returns the position of key among the entries, or the position where it would go. found_out tells
 * which. */
size_t entries_find(const struct fkv_store *store, const uint8_t *key, size_t key_length,
                    bool *found_out);

/* Reports whether key is among the entries. */
bool entries_contains(const struct fkv_store *store, const uint8_t *key, size_t key_length);

/* Sets the value of key, adding the key when it is absent. */
void entries_put(struct fkv_store *store, const uint8_t *key, size_t key_length,
                 const uint8_t *value, size_t value_length);

/* Removes key when it is present. */
void entries_remove(struct fkv_store *store, const uint8_t *key, size_t key_length);

/* Removes the entry at position. */
void entries_remove_at(struct fkv_store *store, size_t position);

/* Removes every entry of the table. */
void entries_clear(struct fkv_store *store);

#endif
