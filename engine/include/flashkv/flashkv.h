#ifndef FLASHKV_FLASHKV_H
#define FLASHKV_FLASHKV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flashkv/config.h"
#include "flashkv/flash_port.h"
#include "flashkv/status.h"

/* A live key and its value, held in RAM. The store keeps its entries sorted by key bytes. */
struct fkv_entry {
    uint8_t key_length;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint16_t value_length;
    uint8_t value[FKV_MAX_VALUE_BYTES];
};

/* The store. The caller allocates it; the engine alone reads and writes its fields. A store filled
 * with zero bytes is closed. */
struct fkv_store {
    struct fkv_flash_port port;
    bool open;
    size_t entry_count;
    struct fkv_entry entries[FKV_MAX_KEYS];
    bool sector_in_chain[FKV_MAX_SECTORS];
    size_t active_sector;
    size_t active_offset_bytes;
    bool session_started;
    uint32_t next_sequence;
    uint32_t next_transaction;
};

/* Erases every sector of the flash behind port and opens an empty store on it. Returns
 * INVALID_ARGUMENT for a NULL argument or a geometry the engine does not accept, and FLASH_ERROR
 * when an erase fails; the store is then closed. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_format(struct fkv_store *store,
                                                  const struct fkv_flash_port *port);

/* Opens the store on the flash behind port. Flash with no valid sector header opens as an empty
 * store. Flash with a valid sector header returns RECOVERY_REQUIRED and leaves the store closed. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_open(struct fkv_store *store,
                                                const struct fkv_flash_port *port);

/* Copies the value of key into value and sets length_out to its length. Returns NOT_FOUND when the
 * key is absent, and BUFFER_TOO_SMALL with length_out set, copying nothing, when capacity is below
 * the value length. key_length is 1 to FKV_MAX_KEY_BYTES. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_get(struct fkv_store *store, const uint8_t *key,
                                               size_t key_length, uint8_t *value, size_t capacity,
                                               size_t *length_out);

/* Stores value under key as one transaction. value_length is at most FKV_MAX_VALUE_BYTES. Returns
 * CAPACITY, writing nothing, for a new key beyond FKV_MAX_KEYS, and NO_SPACE when no sector is
 * free. key_length is 1 to FKV_MAX_KEY_BYTES. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_put(struct fkv_store *store, const uint8_t *key,
                                               size_t key_length, const uint8_t *value,
                                               size_t value_length);

/* Removes key as one transaction. Returns NOT_FOUND, writing nothing, when the key is absent.
 * key_length is 1 to FKV_MAX_KEY_BYTES. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_delete(struct fkv_store *store, const uint8_t *key,
                                                  size_t key_length);

#endif
