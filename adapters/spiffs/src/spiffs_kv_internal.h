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
    SPIFFS_KV_RECORD_LENGTH_OFFSET = 4,
    SPIFFS_KV_RECORD_TRAILER_BYTES = 4,
    /* The longest value of a slot, so that every record fits a fixed buffer of the adapter. */
    SPIFFS_KV_MAX_VALUE_BYTES = 256,
    SPIFFS_KV_RECORD_MAX_BYTES =
        SPIFFS_KV_RECORD_HEADER_BYTES + SPIFFS_KV_MAX_VALUE_BYTES + SPIFFS_KV_RECORD_TRAILER_BYTES,
    /* The two slots of a key, a and b, index the slot buffers. */
    SPIFFS_KV_SLOT_A = 0,
    SPIFFS_KV_SLOT_B = 1,
    SPIFFS_KV_SLOT_COUNT = 2,
    /* "/", two hexadecimal digits per key byte, ".", the slot letter, and the terminating NUL. */
    SPIFFS_KV_PATH_CAPACITY = 1 + (2 * SPIFFS_KV_MAX_KEY_BYTES) + 2 + 1
};

struct spiffs_kv {
    struct fsim_device *device;
    /* The layout of the device, taken from its geometry at create. */
    uint32_t sector_size_bytes;
    uint32_t sector_count;
    spiffs_config config;
    spiffs filesystem;
    u8_t work[2 * SPIFFS_KV_PAGE_SIZE_BYTES];
    u8_t fd_space[SPIFFS_KV_OPEN_FILE_LIMIT * sizeof(spiffs_fd)];
    bool mounted;
    /* Set by spiffs_kv_create_with_check: every mount runs SPIFFS_check after the library's mount.
     */
    bool check_on_mount;
    /* Each slot of a key is read once into its own buffer, and get copies the value it checked. */
    uint8_t slot_records[SPIFFS_KV_SLOT_COUNT][SPIFFS_KV_RECORD_MAX_BYTES];
    /* The record that put writes. */
    uint8_t write_record[SPIFFS_KV_RECORD_MAX_BYTES];
};

/* Writes the file name of one slot of `key`: "/" and the key as lowercase hexadecimal, then "."
 * and the slot letter `a` or `b`. Returns false for empty or oversized keys. */
bool spiffs_kv_slot_path(const uint8_t *key, size_t key_length_bytes, char slot,
                         char path[SPIFFS_KV_PATH_CAPACITY]);

/* The read callback of the library: reads `size` bytes at `address` of `file_system`'s device into
 * `destination`. Returns SPIFFS_OK when the device accepts the read. Otherwise returns
 * SPIFFS_ERR_INTERNAL and sets every byte of `destination` to zero. */
s32_t spiffs_kv_hal_read(spiffs *file_system, u32_t address, u32_t size, u8_t *destination);

/* The erase callback of the library: erases the sectors of a range of `file_system`'s device. */
s32_t spiffs_kv_hal_erase(spiffs *file_system, u32_t address, u32_t size);

/* Maps the status that SPIFFS_check returns to an adapter status: OK, DEVICE_ERROR when a flash
 * access failed during the check, and LIBRARY_ERROR for a finding that the check does not mend. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_check_status(s32_t check_status);

#endif
