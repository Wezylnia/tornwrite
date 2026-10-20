#ifndef SPIFFS_KV_SPIFFS_KV_INTERNAL_H
#define SPIFFS_KV_SPIFFS_KV_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <spiffs.h>
#include <spiffs_kv/spiffs_kv.h>
#include <spiffs_nucleus.h>

/* Shared by the adapter and its white-box tests. The adapter's public interface is spiffs_kv.h. */

enum {
    SPIFFS_KV_PAGE_SIZE_BYTES = 256,
    SPIFFS_KV_OPEN_FILE_LIMIT = 4,
    /* A slot record is generation (4 bytes), value length (2 bytes), value, and CRC32C (4 bytes).
     */
    SPIFFS_KV_RECORD_HEADER_BYTES = 6,
    SPIFFS_KV_RECORD_TRAILER_BYTES = 4,
    SPIFFS_KV_MAX_VALUE_BYTES = 65535,
    /* "/", two hexadecimal digits per key byte, ".", the slot letter, and the terminating NUL. */
    SPIFFS_KV_PATH_CAPACITY = 1 + (2 * SPIFFS_KV_MAX_KEY_BYTES) + 2 + 1
};

struct spiffs_kv {
    struct fsim_device *device;
    spiffs_config config;
    spiffs filesystem;
    u8_t work[2 * SPIFFS_KV_PAGE_SIZE_BYTES];
    u8_t fd_space[SPIFFS_KV_OPEN_FILE_LIMIT * sizeof(spiffs_fd)];
    bool mounted;
};

/* Writes the file name of one slot of `key`: "/" and the key as lowercase hexadecimal, then "."
 * and the slot letter `a` or `b`. Returns false for empty or oversized keys. */
bool spiffs_kv_slot_path(const uint8_t *key, size_t key_length_bytes, char slot,
                         char path[SPIFFS_KV_PATH_CAPACITY]);

#endif
