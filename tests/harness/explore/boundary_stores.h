#ifndef FLASH_DURABILITY_TESTS_HARNESS_EXPLORE_BOUNDARY_STORES_H
#define FLASH_DURABILITY_TESTS_HARNESS_EXPLORE_BOUNDARY_STORES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <scan/scan.h>
#include <scan/target.h>

/* Four small stores, each behind the scan target interface, that sit on the border of two
 * neighbouring medium models: each is correct under the more benign model of its pair and violates
 * an oracle rule under the next one. They share one layout and differ in the order of their
 * programs, in what they read and in what they trust.
 *
 * The flash has 8 sectors of 64 bytes and a program and read unit of one byte. A record fills the
 * start of a sector of its own, so a put erases the next free sector first:
 *   byte 0       marker: 0xFF erased, 0x00 programmed
 *   bytes 1-4    key
 *   byte 5       kind: put or delete
 *   byte 6       value length
 *   bytes 7-22   value, padded with 0xFF
 * A mount finds the sector after the last one whose marker is not erased; a lookup scans the
 * sectors from the last to the first. A delete is a record of its own. The log holds at most eight
 * records, and a put into a full log returns NO_SPACE. */

#define BOUNDARY_SECTOR_BYTES 64U
#define BOUNDARY_SECTOR_COUNT 8U
#define BOUNDARY_KEY_BYTES    4U
#define BOUNDARY_VALUE_BYTES  16U
#define BOUNDARY_MARKER_BYTES 1U
#define BOUNDARY_BODY_BYTES   22U
#define BOUNDARY_RECORD_BYTES (BOUNDARY_MARKER_BYTES + BOUNDARY_BODY_BYTES)
#define BOUNDARY_HEADER_BYTES 7U

#define BOUNDARY_MARKER_ERASED     0xFFU
#define BOUNDARY_MARKER_PROGRAMMED 0x00U
#define BOUNDARY_KIND_PUT          0x50U
#define BOUNDARY_KIND_DELETE       0x44U
#define BOUNDARY_KEY_OFFSET        1U
#define BOUNDARY_KIND_OFFSET       5U
#define BOUNDARY_LENGTH_OFFSET     6U
#define BOUNDARY_VALUE_OFFSET      7U

/* How a store writes a record, reads a marker and mounts. */
enum boundary_store_kind {
    /* The header, with the marker, is programmed first and the value second; nothing says that the
     * value is complete. A lookup trusts a marker that is not erased. */
    BOUNDARY_TWO_PROGRAMS,
    /* The marker, the header and the value are programmed together, marker first. A lookup trusts
     * a marker that is not erased. */
    BOUNDARY_MARKER_FIRST,
    /* The body is programmed first and the marker last. A lookup reads the marker, reads the value
     * and reads the marker again, and answers NOT_FOUND when the marker has become erased. */
    BOUNDARY_DOUBLE_READ,
    /* The body is programmed first and the marker last. A mount programs the marker of the last
     * record again, erases the older records of the same key and the sector after the last record;
     * a lookup trusts a marker that is programmed. */
    BOUNDARY_REPAIR
};

struct boundary_store {
    struct fsim_device *device;
    enum boundary_store_kind kind;
    size_t next_sector;
};

static inline enum kv_status boundary_read(const struct boundary_store *store, size_t address,
                                           uint8_t *bytes, size_t length)
{
    return fsim_read(store->device, address, bytes, length) == FSIM_STATUS_OK ? KV_STATUS_OK
                                                                              : KV_STATUS_IO_ERROR;
}

static inline enum kv_status boundary_program(const struct boundary_store *store, size_t address,
                                              const uint8_t *bytes, size_t length)
{
    return fsim_program(store->device, address, bytes, length) == FSIM_STATUS_OK
               ? KV_STATUS_OK
               : KV_STATUS_IO_ERROR;
}

static inline enum kv_status boundary_erase(const struct boundary_store *store, size_t sector)
{
    return fsim_erase_sector(store->device, sector) == FSIM_STATUS_OK ? KV_STATUS_OK
                                                                      : KV_STATUS_IO_ERROR;
}

static inline size_t boundary_address(size_t sector)
{
    return sector * BOUNDARY_SECTOR_BYTES;
}

static inline enum kv_status boundary_read_marker(const struct boundary_store *store, size_t sector,
                                                  uint8_t *marker_out)
{
    return boundary_read(store, boundary_address(sector), marker_out, BOUNDARY_MARKER_BYTES);
}

/* Programs the record of a put or a delete into the next free sector, in the order of the store's
 * kind, after erasing the sector. */
static enum kv_status boundary_append(struct boundary_store *store, const uint8_t *key,
                                      uint8_t kind, size_t value_length, const uint8_t *value)
{
    uint8_t record[BOUNDARY_RECORD_BYTES];
    const uint8_t programmed = BOUNDARY_MARKER_PROGRAMMED;

    if (store->next_sector >= BOUNDARY_SECTOR_COUNT) {
        return KV_STATUS_NO_SPACE;
    }
    memset(record, 0xFF, sizeof(record));
    record[0] = BOUNDARY_MARKER_PROGRAMMED;
    memcpy(&record[BOUNDARY_KEY_OFFSET], key, BOUNDARY_KEY_BYTES);
    record[BOUNDARY_KIND_OFFSET] = kind;
    record[BOUNDARY_LENGTH_OFFSET] = (uint8_t)value_length;
    if (value_length > 0U) {
        memcpy(&record[BOUNDARY_VALUE_OFFSET], value, value_length);
    }
    const size_t address = boundary_address(store->next_sector);
    enum kv_status status = boundary_erase(store, store->next_sector);
    if (status != KV_STATUS_OK) {
        return status;
    }
    switch (store->kind) {
    case BOUNDARY_TWO_PROGRAMS:
        status = boundary_program(store, address, record, BOUNDARY_HEADER_BYTES);
        if (status == KV_STATUS_OK) {
            status = boundary_program(store, address + BOUNDARY_VALUE_OFFSET,
                                      &record[BOUNDARY_VALUE_OFFSET], BOUNDARY_VALUE_BYTES);
        }
        break;
    case BOUNDARY_MARKER_FIRST:
        status = boundary_program(store, address, record, BOUNDARY_RECORD_BYTES);
        break;
    case BOUNDARY_DOUBLE_READ:
    case BOUNDARY_REPAIR:
        status = boundary_program(store, address + BOUNDARY_MARKER_BYTES,
                                  &record[BOUNDARY_MARKER_BYTES], BOUNDARY_BODY_BYTES);
        if (status == KV_STATUS_OK) {
            status = boundary_program(store, address, &programmed, BOUNDARY_MARKER_BYTES);
        }
        break;
    }
    if (status == KV_STATUS_OK) {
        ++store->next_sector;
    }
    return status;
}

/* Reads the body of the record in `sector` into `body`. */
static inline enum kv_status boundary_read_body(const struct boundary_store *store, size_t sector,
                                                uint8_t body[BOUNDARY_BODY_BYTES])
{
    return boundary_read(store, boundary_address(sector) + BOUNDARY_MARKER_BYTES, body,
                         BOUNDARY_BODY_BYTES);
}

/* Reads the marker of `sector` and tells whether the store's kind takes the record as present: a
 * marker that is not erased for the stores that trust it, and a programmed marker for the store
 * that repairs. */
static enum kv_status boundary_record_present(const struct boundary_store *store, size_t sector,
                                              bool *present_out)
{
    uint8_t marker = 0U;
    const enum kv_status status = boundary_read_marker(store, sector, &marker);

    if (store->kind == BOUNDARY_REPAIR) {
        *present_out = marker == BOUNDARY_MARKER_PROGRAMMED;
    } else {
        *present_out = marker != BOUNDARY_MARKER_ERASED;
    }
    return status;
}

/* Finds the newest record of `key` and copies its body into `body`. Returns NOT_FOUND when the
 * newest record is a delete or none exists. */
static enum kv_status boundary_lookup(const struct boundary_store *store, const uint8_t *key,
                                      uint8_t body[BOUNDARY_BODY_BYTES])
{
    for (size_t sector = BOUNDARY_SECTOR_COUNT; sector > 0U; --sector) {
        const size_t index = sector - 1U;
        bool present = false;
        enum kv_status status = boundary_record_present(store, index, &present);
        if (status != KV_STATUS_OK) {
            return status;
        }
        if (!present) {
            continue;
        }
        status = boundary_read_body(store, index, body);
        if (status != KV_STATUS_OK) {
            return status;
        }
        if (memcmp(body, key, BOUNDARY_KEY_BYTES) != 0) {
            continue;
        }
        if (store->kind == BOUNDARY_DOUBLE_READ) {
            uint8_t marker = 0U;
            status = boundary_read_marker(store, index, &marker);
            if (status != KV_STATUS_OK) {
                return status;
            }
            if (marker == BOUNDARY_MARKER_ERASED) {
                return KV_STATUS_NOT_FOUND;
            }
        }
        return body[BOUNDARY_KIND_OFFSET - BOUNDARY_MARKER_BYTES] == BOUNDARY_KIND_PUT
                   ? KV_STATUS_OK
                   : KV_STATUS_NOT_FOUND;
    }
    return KV_STATUS_NOT_FOUND;
}

/* The mount of the store that repairs: programs the marker of the last record again, then erases
 * the older records of the same key. */
static enum kv_status boundary_repair_last_record(const struct boundary_store *store, size_t last)
{
    const uint8_t programmed = BOUNDARY_MARKER_PROGRAMMED;
    uint8_t body[BOUNDARY_BODY_BYTES];
    enum kv_status status =
        boundary_program(store, boundary_address(last), &programmed, BOUNDARY_MARKER_BYTES);
    if (status == KV_STATUS_OK) {
        status = boundary_read_body(store, last, body);
    }
    for (size_t sector = 0U; status == KV_STATUS_OK && sector < last; ++sector) {
        uint8_t older[BOUNDARY_BODY_BYTES];
        uint8_t marker = 0U;
        status = boundary_read_marker(store, sector, &marker);
        if (status == KV_STATUS_OK && marker == BOUNDARY_MARKER_PROGRAMMED) {
            status = boundary_read_body(store, sector, older);
        }
        if (status == KV_STATUS_OK && marker == BOUNDARY_MARKER_PROGRAMMED &&
            memcmp(older, body, BOUNDARY_KEY_BYTES) == 0) {
            status = boundary_erase(store, sector);
        }
    }
    return status;
}

/* Finds the sector after the last record whose marker is not erased. */
static enum kv_status boundary_mount_log(struct boundary_store *store)
{
    size_t last = 0U;
    bool found = false;

    for (size_t sector = 0U; sector < BOUNDARY_SECTOR_COUNT; ++sector) {
        uint8_t marker = 0U;
        const enum kv_status status = boundary_read_marker(store, sector, &marker);
        if (status != KV_STATUS_OK) {
            return status;
        }
        if (marker != BOUNDARY_MARKER_ERASED) {
            last = sector;
            found = true;
        }
    }
    store->next_sector = found ? last + 1U : 0U;
    if (store->kind != BOUNDARY_REPAIR) {
        return KV_STATUS_OK;
    }
    const enum kv_status status = found ? boundary_repair_last_record(store, last) : KV_STATUS_OK;
    if (status != KV_STATUS_OK || store->next_sector >= BOUNDARY_SECTOR_COUNT) {
        return status;
    }
    return boundary_erase(store, store->next_sector);
}

static enum kv_status boundary_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                   const uint8_t *value, size_t value_length_bytes)
{
    struct boundary_store *store = context;

    if (store == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (key == NULL || key_length_bytes != BOUNDARY_KEY_BYTES || value == NULL ||
        value_length_bytes == 0U || value_length_bytes > BOUNDARY_VALUE_BYTES) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return boundary_append(store, key, BOUNDARY_KIND_PUT, value_length_bytes, value);
}

static enum kv_status boundary_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                   uint8_t *value, size_t value_capacity_bytes,
                                   size_t *value_length_out)
{
    const struct boundary_store *store = context;
    uint8_t body[BOUNDARY_BODY_BYTES];

    if (store == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (key == NULL || key_length_bytes != BOUNDARY_KEY_BYTES || value_length_out == NULL ||
        (value == NULL && value_capacity_bytes != 0U)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const enum kv_status status = boundary_lookup(store, key, body);
    if (status != KV_STATUS_OK) {
        return status;
    }
    size_t length = body[BOUNDARY_LENGTH_OFFSET - BOUNDARY_MARKER_BYTES];
    if (length > BOUNDARY_VALUE_BYTES) {
        length = BOUNDARY_VALUE_BYTES;
    }
    if (value_capacity_bytes < length) {
        return KV_STATUS_BUFFER_TOO_SMALL;
    }
    if (length > 0U) {
        memcpy(value, &body[BOUNDARY_VALUE_OFFSET - BOUNDARY_MARKER_BYTES], length);
    }
    *value_length_out = length;
    return KV_STATUS_OK;
}

static enum kv_status boundary_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    struct boundary_store *store = context;
    uint8_t body[BOUNDARY_BODY_BYTES];

    if (store == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (key == NULL || key_length_bytes != BOUNDARY_KEY_BYTES) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const enum kv_status status = boundary_lookup(store, key, body);
    if (status != KV_STATUS_OK) {
        return status;
    }
    return boundary_append(store, key, BOUNDARY_KIND_DELETE, 0U, NULL);
}

static enum kv_status boundary_sync(void *context)
{
    return context == NULL ? KV_STATUS_INVALID_ARGUMENT : KV_STATUS_OK;
}

static enum kv_status boundary_reopen(void *context)
{
    struct boundary_store *store = context;

    return store == NULL ? KV_STATUS_INVALID_ARGUMENT : boundary_mount_log(store);
}

static bool boundary_supports_geometry(const struct fsim_geometry *geometry)
{
    return geometry->sector_size_bytes == BOUNDARY_SECTOR_BYTES &&
           geometry->sector_count == BOUNDARY_SECTOR_COUNT && geometry->read_unit_bytes == 1U &&
           geometry->program_unit_bytes == 1U;
}

static enum scan_status boundary_create(struct fsim_device *device, void **adapter_out,
                                        enum boundary_store_kind kind)
{
    struct boundary_store *store = calloc(1U, sizeof(*store));

    if (store == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    store->device = device;
    store->kind = kind;
    *adapter_out = store;
    return SCAN_STATUS_OK;
}

static enum scan_status boundary_create_two_programs(struct fsim_device *device, void **adapter_out)
{
    return boundary_create(device, adapter_out, BOUNDARY_TWO_PROGRAMS);
}

static enum scan_status boundary_create_marker_first(struct fsim_device *device, void **adapter_out)
{
    return boundary_create(device, adapter_out, BOUNDARY_MARKER_FIRST);
}

static enum scan_status boundary_create_double_read(struct fsim_device *device, void **adapter_out)
{
    return boundary_create(device, adapter_out, BOUNDARY_DOUBLE_READ);
}

static enum scan_status boundary_create_repair(struct fsim_device *device, void **adapter_out)
{
    return boundary_create(device, adapter_out, BOUNDARY_REPAIR);
}

static void boundary_destroy(void *adapter)
{
    free(adapter);
}

static enum scan_status boundary_format_and_mount(void *adapter)
{
    struct boundary_store *store = adapter;

    for (size_t sector = 0U; sector < BOUNDARY_SECTOR_COUNT; ++sector) {
        if (boundary_erase(store, sector) != KV_STATUS_OK) {
            return SCAN_STATUS_IO_ERROR;
        }
    }
    store->next_sector = 0U;
    return SCAN_STATUS_OK;
}

static enum scan_status boundary_mount(void *adapter)
{
    return boundary_mount_log(adapter) == KV_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_IO_ERROR;
}

static struct kv_store boundary_as_store(void *adapter)
{
    return (struct kv_store){.context = adapter,
                             .put = boundary_put,
                             .get = boundary_get,
                             .remove = boundary_remove,
                             .sync = boundary_sync,
                             .reopen = boundary_reopen,
                             .maintenance = NULL};
}

/* Writes a key and its value in two programs with no commit: correct on a flash that applies each
 * operation whole or not at all and is never cut, since a cut between the programs leaves a record
 * whose value is erased. */
static const struct scan_target boundary_two_program_target = {
    .name = "two_program_store",
    .supports_geometry = boundary_supports_geometry,
    .create = boundary_create_two_programs,
    .destroy = boundary_destroy,
    .format_and_mount = boundary_format_and_mount,
    .mount = boundary_mount,
    .as_store = boundary_as_store,
    .key_limit = 0U};

/* Trusts a marker that is programmed in the same operation as the value that it vouches for:
 * correct on a flash that applies each operation whole or not at all, since an interrupted program
 * can leave the marker programmed and the value partly programmed. */
static const struct scan_target boundary_marker_first_target = {
    .name = "marker_first_store",
    .supports_geometry = boundary_supports_geometry,
    .create = boundary_create_marker_first,
    .destroy = boundary_destroy,
    .format_and_mount = boundary_format_and_mount,
    .mount = boundary_mount,
    .as_store = boundary_as_store,
    .key_limit = 0U};

/* Reads a marker twice and decides twice: correct on a flash whose reads of a byte agree, since a
 * byte that reads differently between the two reads makes a record vanish between them. */
static const struct scan_target boundary_double_read_target = {
    .name = "double_read_store",
    .supports_geometry = boundary_supports_geometry,
    .create = boundary_create_double_read,
    .destroy = boundary_destroy,
    .format_and_mount = boundary_format_and_mount,
    .mount = boundary_mount,
    .as_store = boundary_as_store,
    .key_limit = 0U};

/* Repairs a torn marker by programming over it and then trusts it, erasing the older record of the
 * key: correct on a flash where a program that clears an unstable bit settles it, and wrong where
 * the bit stays unstable and the marker may read erased afterwards. */
static const struct scan_target boundary_repair_target = {
    .name = "repairing_store",
    .supports_geometry = boundary_supports_geometry,
    .create = boundary_create_repair,
    .destroy = boundary_destroy,
    .format_and_mount = boundary_format_and_mount,
    .mount = boundary_mount,
    .as_store = boundary_as_store,
    .key_limit = 0U};

#endif
