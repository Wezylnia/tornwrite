#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <spiffs.h>
#include <spiffs_kv/crc32c.h>
#include <spiffs_kv/spiffs_kv.h>
#include <spiffs_nucleus.h>

#include "spiffs_kv_internal.h"

/* A key byte is written as two hexadecimal digits of four bits each. */
#define SPIFFS_KV_HEX_DIGIT_BITS 4U
#define SPIFFS_KV_HEX_DIGIT_MASK 0x0FU
/* The little-endian fields of a slot record. */
#define SPIFFS_KV_BITS_PER_BYTE 8U
#define SPIFFS_KV_LOW_BYTE_MASK 0xFFU
#define SPIFFS_KV_U32_BYTES     4U

/* The library passes the file system it operates on to every flash callback. The adapter is stored
 * as that file system's user data, so each callback reaches the flash of its own adapter only. */
static struct spiffs_kv *spiffs_kv_from_file_system(const spiffs *file_system)
{
    return file_system == NULL ? NULL : file_system->user_data;
}

/* Sets the first `size` bytes of `destination` to zero. Does nothing for a NULL destination. */
static void spiffs_kv_zero_fill(u8_t *destination, u32_t size)
{
    if (destination != NULL) {
        memset(destination, 0, size);
    }
}

s32_t spiffs_kv_hal_read(spiffs *file_system, u32_t address, u32_t size, u8_t *destination)
{
    const struct spiffs_kv *adapter = spiffs_kv_from_file_system(file_system);
    if (adapter == NULL ||
        fsim_read(adapter->device, address, destination, size) != FSIM_STATUS_OK) {
        spiffs_kv_zero_fill(destination, size);
        return SPIFFS_ERR_INTERNAL;
    }
    return SPIFFS_OK;
}

static s32_t spiffs_kv_hal_write(spiffs *file_system, u32_t address, u32_t size, u8_t *source)
{
    const struct spiffs_kv *adapter = spiffs_kv_from_file_system(file_system);
    if (adapter == NULL) {
        return SPIFFS_ERR_INTERNAL;
    }
    return fsim_program(adapter->device, address, source, size) == FSIM_STATUS_OK
               ? SPIFFS_OK
               : SPIFFS_ERR_INTERNAL;
}

/* Erases every sector covered by the range. The library passes whole sectors. A range that is not
 * whole sectors, or whose end lies beyond the device, is refused before any sector is erased. The
 * end is compared with the device size before it is computed, so it cannot wrap. */
s32_t spiffs_kv_hal_erase(spiffs *file_system, u32_t address, u32_t size)
{
    const struct spiffs_kv *adapter = spiffs_kv_from_file_system(file_system);
    if (adapter == NULL) {
        return SPIFFS_ERR_INTERNAL;
    }
    const u32_t sector_size = adapter->sector_size_bytes;
    const u32_t device_size = adapter->sector_size_bytes * adapter->sector_count;
    if (address % sector_size != 0U || size % sector_size != 0U || address > device_size ||
        size > device_size - address) {
        return SPIFFS_ERR_INTERNAL;
    }
    const u32_t first_sector = address / sector_size;
    const u32_t end_sector = (address + size) / sector_size;
    for (u32_t sector = first_sector; sector < end_sector; ++sector) {
        if (fsim_erase_sector(adapter->device, sector) != FSIM_STATUS_OK) {
            return SPIFFS_ERR_INTERNAL;
        }
    }
    return SPIFFS_OK;
}

/* The flash layouts that the adapter takes, as sector size and sector count. Each is programmed one
 * byte at a time. */
struct spiffs_kv_layout {
    uint32_t sector_size_bytes;
    uint32_t sector_count;
};

static const struct spiffs_kv_layout spiffs_kv_layouts[] = {
    {4096U, 16U},
    {16384U, 4U},
    {131072U, 7U},
};

bool spiffs_kv_supports_geometry(const struct fsim_geometry *geometry)
{
    const size_t layout_count = sizeof(spiffs_kv_layouts) / sizeof(spiffs_kv_layouts[0]);
    if (geometry->program_unit_bytes != SPIFFS_KV_PROGRAM_UNIT_BYTES) {
        return false;
    }
    for (size_t index = 0U; index < layout_count; ++index) {
        if (geometry->sector_size_bytes == spiffs_kv_layouts[index].sector_size_bytes &&
            geometry->sector_count == spiffs_kv_layouts[index].sector_count) {
            return true;
        }
    }
    return false;
}

static void spiffs_kv_configure(struct spiffs_kv *adapter)
{
    const uint32_t device_size = adapter->sector_size_bytes * adapter->sector_count;
    adapter->config = (spiffs_config){
        .hal_read_f = spiffs_kv_hal_read,
        .hal_write_f = spiffs_kv_hal_write,
        .hal_erase_f = spiffs_kv_hal_erase,
        .phys_size = device_size,
        .phys_addr = 0U,
        .phys_erase_block = adapter->sector_size_bytes,
        .log_block_size = adapter->sector_size_bytes,
        .log_page_size = SPIFFS_KV_PAGE_SIZE_BYTES,
    };
}

static enum spiffs_kv_status spiffs_kv_create_configured(struct fsim_device *device,
                                                         bool check_on_mount,
                                                         struct spiffs_kv **adapter_out)
{
    if (adapter_out == NULL) {
        return SPIFFS_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    if (device == NULL) {
        return SPIFFS_KV_STATUS_INVALID_ARGUMENT;
    }
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    if (fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK) {
        return SPIFFS_KV_STATUS_DEVICE_ERROR;
    }
    if (!spiffs_kv_supports_geometry(&geometry)) {
        return SPIFFS_KV_STATUS_INVALID_ARGUMENT;
    }
    struct spiffs_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return SPIFFS_KV_STATUS_NO_MEMORY;
    }
    adapter->device = device;
    adapter->check_on_mount = check_on_mount;
    /* The layout matched a table entry, so both values fit in 32 bits. */
    adapter->sector_size_bytes = (uint32_t)geometry.sector_size_bytes;
    adapter->sector_count = (uint32_t)geometry.sector_count;
    spiffs_kv_configure(adapter);
    adapter->filesystem.user_data = adapter;
    *adapter_out = adapter;
    return SPIFFS_KV_STATUS_OK;
}

enum spiffs_kv_status spiffs_kv_create(struct fsim_device *device, struct spiffs_kv **adapter_out)
{
    return spiffs_kv_create_configured(device, false, adapter_out);
}

enum spiffs_kv_status spiffs_kv_create_with_check(struct fsim_device *device,
                                                  struct spiffs_kv **adapter_out)
{
    return spiffs_kv_create_configured(device, true, adapter_out);
}

/* Every status other than OK and DEVICE_ERROR is a finding of the library. */
enum spiffs_kv_status spiffs_kv_check_status(s32_t check_status)
{
    if (check_status == SPIFFS_OK) {
        return SPIFFS_KV_STATUS_OK;
    }
    if (check_status == SPIFFS_ERR_INTERNAL) {
        return SPIFFS_KV_STATUS_DEVICE_ERROR;
    }
    return SPIFFS_KV_STATUS_LIBRARY_ERROR;
}

/* Mounts the file system with the adapter's configuration and buffers. A mount of an unformatted
 * device fails; the format below relies on the configuration and buffers remaining in place. */
static s32_t spiffs_kv_attach(struct spiffs_kv *adapter)
{
    return SPIFFS_mount(&adapter->filesystem, &adapter->config, adapter->work, adapter->fd_space,
                        sizeof(adapter->fd_space), NULL, 0U, NULL);
}

static enum spiffs_kv_status spiffs_kv_mount_image(struct spiffs_kv *adapter)
{
    if (spiffs_kv_attach(adapter) != SPIFFS_OK) {
        return SPIFFS_KV_STATUS_LIBRARY_ERROR;
    }
    adapter->mounted = true;
    return SPIFFS_KV_STATUS_OK;
}

/* Mounts the image and, for a checked adapter, runs SPIFFS_check on it. A check status other than
 * OK unmounts the file system again. */
static enum spiffs_kv_status spiffs_kv_mount_checked(struct spiffs_kv *adapter)
{
    const enum spiffs_kv_status mounted = spiffs_kv_mount_image(adapter);
    if (mounted != SPIFFS_KV_STATUS_OK || !adapter->check_on_mount) {
        return mounted;
    }
    const enum spiffs_kv_status checked =
        spiffs_kv_check_status(SPIFFS_check(&adapter->filesystem));
    if (checked != SPIFFS_KV_STATUS_OK) {
        SPIFFS_unmount(&adapter->filesystem);
        adapter->mounted = false;
    }
    return checked;
}

enum spiffs_kv_status spiffs_kv_format(struct spiffs_kv *adapter)
{
    if (adapter == NULL || adapter->mounted) {
        return SPIFFS_KV_STATUS_INVALID_ARGUMENT;
    }
    if (spiffs_kv_attach(adapter) == SPIFFS_OK) {
        SPIFFS_unmount(&adapter->filesystem);
    }
    if (SPIFFS_format(&adapter->filesystem) != SPIFFS_OK) {
        return SPIFFS_KV_STATUS_LIBRARY_ERROR;
    }
    return spiffs_kv_mount_image(adapter);
}

enum spiffs_kv_status spiffs_kv_mount(struct spiffs_kv *adapter)
{
    if (adapter == NULL || adapter->mounted) {
        return SPIFFS_KV_STATUS_INVALID_ARGUMENT;
    }
    return spiffs_kv_mount_checked(adapter);
}

void spiffs_kv_destroy(struct spiffs_kv *adapter)
{
    if (adapter == NULL) {
        return;
    }
    if (adapter->mounted) {
        SPIFFS_unmount(&adapter->filesystem);
    }
    free(adapter);
}

bool spiffs_kv_slot_path(const uint8_t *key, size_t key_length_bytes, char slot,
                         char path[SPIFFS_KV_PATH_CAPACITY])
{
    static const char digits[] = "0123456789abcdef";
    if (key == NULL || key_length_bytes == 0U || key_length_bytes > SPIFFS_KV_MAX_KEY_BYTES) {
        return false;
    }
    path[0] = '/';
    for (size_t index = 0U; index < key_length_bytes; ++index) {
        path[1U + (2U * index)] = digits[(size_t)(key[index] >> SPIFFS_KV_HEX_DIGIT_BITS)];
        path[1U + (2U * index) + 1U] = digits[(size_t)(key[index] & SPIFFS_KV_HEX_DIGIT_MASK)];
    }
    path[1U + (2U * key_length_bytes)] = '.';
    path[2U + (2U * key_length_bytes)] = slot;
    path[3U + (2U * key_length_bytes)] = '\0';
    return true;
}

/* A slot file is missing, invalid (unreadable, short, of the wrong length, or with a CRC32C that
 * does not match), or valid with the generation and value length in its header. */
enum spiffs_kv_slot_state { SPIFFS_KV_SLOT_MISSING, SPIFFS_KV_SLOT_INVALID, SPIFFS_KV_SLOT_VALID };

struct spiffs_kv_slot {
    enum spiffs_kv_slot_state state;
    uint32_t generation;
    uint16_t value_length;
};

static void spiffs_kv_store_u16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value & SPIFFS_KV_LOW_BYTE_MASK);
    bytes[1] = (uint8_t)(value >> SPIFFS_KV_BITS_PER_BYTE);
}

static void spiffs_kv_store_u32(uint8_t *bytes, uint32_t value)
{
    for (size_t index = 0U; index < SPIFFS_KV_U32_BYTES; ++index) {
        bytes[index] = (uint8_t)(value >> (SPIFFS_KV_BITS_PER_BYTE * index));
    }
}

static uint16_t spiffs_kv_load_u16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] |
                      (uint16_t)((uint16_t)bytes[1] << SPIFFS_KV_BITS_PER_BYTE));
}

static uint32_t spiffs_kv_load_u32(const uint8_t *bytes)
{
    uint32_t value = 0U;
    for (size_t index = 0U; index < SPIFFS_KV_U32_BYTES; ++index) {
        value |= (uint32_t)((uint32_t)bytes[index] << (SPIFFS_KV_BITS_PER_BYTE * index));
    }
    return value;
}

/* Reports whether the record_bytes bytes of a record hold a value whose length matches the file and
 * whose CRC32C matches its trailer. */
static bool spiffs_kv_record_is_valid(const uint8_t *record, size_t record_bytes)
{
    const size_t value_length = spiffs_kv_load_u16(&record[SPIFFS_KV_RECORD_LENGTH_OFFSET]);
    const size_t body_bytes = record_bytes - SPIFFS_KV_RECORD_TRAILER_BYTES;
    return value_length > 0U && body_bytes == SPIFFS_KV_RECORD_HEADER_BYTES + value_length &&
           spiffs_kv_crc32c_finish(
               spiffs_kv_crc32c_update(SPIFFS_KV_CRC32C_INITIAL, record, body_bytes)) ==
               spiffs_kv_load_u32(&record[body_bytes]);
}

/* Reads a slot file once into record, which holds SPIFFS_KV_RECORD_MAX_BYTES, and checks its length
 * and CRC32C. The value of a valid slot is used from record and never read from flash again. A
 * slot that cannot be read in full is invalid rather than an error, because the other slot may
 * still hold the value. */
static struct spiffs_kv_slot spiffs_kv_inspect_slot(struct spiffs_kv *adapter, const char *path,
                                                    uint8_t *record)
{
    struct spiffs_kv_slot slot = {SPIFFS_KV_SLOT_INVALID, 0U, 0U};
    spiffs_stat status;
    const s32_t stat_status = SPIFFS_stat(&adapter->filesystem, path, &status);
    if (stat_status == SPIFFS_ERR_NOT_FOUND) {
        slot.state = SPIFFS_KV_SLOT_MISSING;
        return slot;
    }
    if (stat_status != SPIFFS_OK ||
        status.size < SPIFFS_KV_RECORD_HEADER_BYTES + SPIFFS_KV_RECORD_TRAILER_BYTES ||
        status.size > SPIFFS_KV_RECORD_MAX_BYTES) {
        return slot;
    }
    const spiffs_file file = SPIFFS_open(&adapter->filesystem, path, SPIFFS_RDONLY, 0U);
    if (file < 0) {
        return slot;
    }
    const bool readable =
        SPIFFS_read(&adapter->filesystem, file, record, (s32_t)status.size) == (s32_t)status.size;
    const bool closed = SPIFFS_close(&adapter->filesystem, file) == SPIFFS_OK;
    if (readable && closed && spiffs_kv_record_is_valid(record, status.size)) {
        slot.state = SPIFFS_KV_SLOT_VALID;
        slot.generation = spiffs_kv_load_u32(record);
        slot.value_length = spiffs_kv_load_u16(&record[SPIFFS_KV_RECORD_LENGTH_OFFSET]);
    }
    return slot;
}

/* Returns 'a' or 'b' for the slot that holds the current value: the valid slot with the higher
 * generation, where slot a wins a tie. Returns '\0' when neither slot is valid. */
static char spiffs_kv_current_slot(const struct spiffs_kv_slot *slot_a,
                                   const struct spiffs_kv_slot *slot_b)
{
    const bool a_valid = slot_a->state == SPIFFS_KV_SLOT_VALID;
    const bool b_valid = slot_b->state == SPIFFS_KV_SLOT_VALID;
    if (a_valid && (!b_valid || slot_a->generation >= slot_b->generation)) {
        return 'a';
    }
    return b_valid ? 'b' : '\0';
}

/* Maps the SPIFFS status of a failed record write to a key-value status: a full image is NO_SPACE,
 * and every other failure is an I/O error. */
static enum kv_status spiffs_kv_write_failure(s32_t spiffs_status)
{
    return spiffs_status == SPIFFS_ERR_FULL ? KV_STATUS_NO_SPACE : KV_STATUS_IO_ERROR;
}

/* Writes one slot file in a single write: generation, value length, value, and the CRC32C of the
 * bytes before it. A cut leaves a prefix that fails the CRC, so the slot is then invalid. The value
 * holds at most SPIFFS_KV_MAX_VALUE_BYTES. */
static enum kv_status spiffs_kv_write_record(struct spiffs_kv *adapter, const char *path,
                                             uint32_t generation, const uint8_t *value,
                                             uint16_t value_length)
{
    const size_t body_bytes = (size_t)SPIFFS_KV_RECORD_HEADER_BYTES + value_length;
    const size_t record_bytes = body_bytes + SPIFFS_KV_RECORD_TRAILER_BYTES;
    uint8_t *record = adapter->write_record;
    spiffs_kv_store_u32(record, generation);
    spiffs_kv_store_u16(&record[SPIFFS_KV_RECORD_LENGTH_OFFSET], value_length);
    memcpy(&record[SPIFFS_KV_RECORD_HEADER_BYTES], value, value_length);
    spiffs_kv_store_u32(&record[body_bytes], spiffs_kv_crc32c_finish(spiffs_kv_crc32c_update(
                                                 SPIFFS_KV_CRC32C_INITIAL, record, body_bytes)));
    const spiffs_file file =
        SPIFFS_open(&adapter->filesystem, path, SPIFFS_CREAT | SPIFFS_TRUNC | SPIFFS_WRONLY, 0U);
    if (file < 0) {
        return spiffs_kv_write_failure(file);
    }
    const s32_t written = SPIFFS_write(&adapter->filesystem, file, record, (s32_t)record_bytes);
    const s32_t closed = SPIFFS_close(&adapter->filesystem, file);
    if (written == (s32_t)record_bytes && closed == SPIFFS_OK) {
        return KV_STATUS_OK;
    }
    return spiffs_kv_write_failure(written < 0 ? written : closed);
}

/* Removes a slot file. A missing file, or one that was never found, is already removed. */
static enum kv_status spiffs_kv_delete_slot(struct spiffs_kv *adapter, const char *path,
                                            enum spiffs_kv_slot_state state)
{
    if (state == SPIFFS_KV_SLOT_MISSING) {
        return KV_STATUS_OK;
    }
    const s32_t removed = SPIFFS_remove(&adapter->filesystem, path);
    return removed == SPIFFS_OK || removed == SPIFFS_ERR_NOT_FOUND ? KV_STATUS_OK
                                                                   : KV_STATUS_IO_ERROR;
}

/* Replaces the value atomically: the record goes to the slot that does not hold the current value,
 * with the next generation, so the old value stays intact until the new record is complete. */
static enum kv_status spiffs_kv_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                    const uint8_t *value, size_t value_length_bytes)
{
    struct spiffs_kv *adapter = context;
    char path_a[SPIFFS_KV_PATH_CAPACITY];
    char path_b[SPIFFS_KV_PATH_CAPACITY];
    if (adapter == NULL || !adapter->mounted ||
        !spiffs_kv_slot_path(key, key_length_bytes, 'a', path_a) ||
        !spiffs_kv_slot_path(key, key_length_bytes, 'b', path_b) || value == NULL ||
        value_length_bytes == 0U || value_length_bytes > SPIFFS_KV_MAX_VALUE_BYTES) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct spiffs_kv_slot slot_a =
        spiffs_kv_inspect_slot(adapter, path_a, adapter->slot_records[SPIFFS_KV_SLOT_A]);
    const struct spiffs_kv_slot slot_b =
        spiffs_kv_inspect_slot(adapter, path_b, adapter->slot_records[SPIFFS_KV_SLOT_B]);
    const char current = spiffs_kv_current_slot(&slot_a, &slot_b);
    uint32_t generation = 1U;
    char target = 'a';
    if (current != '\0') {
        const struct spiffs_kv_slot *current_slot = current == 'a' ? &slot_a : &slot_b;
        if (current_slot->generation == UINT32_MAX) {
            return KV_STATUS_NO_SPACE;
        }
        generation = current_slot->generation + 1U;
        target = current == 'a' ? 'b' : 'a';
    }
    return spiffs_kv_write_record(adapter, target == 'a' ? path_a : path_b, generation, value,
                                  (uint16_t)value_length_bytes);
}

static enum kv_status spiffs_kv_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                    uint8_t *value, size_t value_capacity_bytes,
                                    size_t *value_length_out)
{
    struct spiffs_kv *adapter = context;
    char path_a[SPIFFS_KV_PATH_CAPACITY];
    char path_b[SPIFFS_KV_PATH_CAPACITY];
    if (adapter == NULL || !adapter->mounted ||
        !spiffs_kv_slot_path(key, key_length_bytes, 'a', path_a) ||
        !spiffs_kv_slot_path(key, key_length_bytes, 'b', path_b) || value_length_out == NULL ||
        (value == NULL && value_capacity_bytes > 0U)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct spiffs_kv_slot slot_a =
        spiffs_kv_inspect_slot(adapter, path_a, adapter->slot_records[SPIFFS_KV_SLOT_A]);
    const struct spiffs_kv_slot slot_b =
        spiffs_kv_inspect_slot(adapter, path_b, adapter->slot_records[SPIFFS_KV_SLOT_B]);
    const char current = spiffs_kv_current_slot(&slot_a, &slot_b);
    if (current == '\0') {
        return KV_STATUS_NOT_FOUND;
    }
    const struct spiffs_kv_slot *current_slot = current == 'a' ? &slot_a : &slot_b;
    /* A NULL buffer has capacity zero, which is too small for any stored value, since a valid slot
     * holds at least one byte. */
    if (current_slot->value_length > value_capacity_bytes || value == NULL) {
        return KV_STATUS_BUFFER_TOO_SMALL;
    }
    const uint8_t *record =
        adapter->slot_records[current == 'a' ? SPIFFS_KV_SLOT_A : SPIFFS_KV_SLOT_B];
    memcpy(value, &record[SPIFFS_KV_RECORD_HEADER_BYTES], current_slot->value_length);
    *value_length_out = current_slot->value_length;
    return KV_STATUS_OK;
}

/* Removes the older slot first and the current one last, so a cut between the two leaves the value
 * in place and the remove unacknowledged. A key with no valid slot is reported as absent. */
static enum kv_status spiffs_kv_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    struct spiffs_kv *adapter = context;
    char path_a[SPIFFS_KV_PATH_CAPACITY];
    char path_b[SPIFFS_KV_PATH_CAPACITY];
    if (adapter == NULL || !adapter->mounted ||
        !spiffs_kv_slot_path(key, key_length_bytes, 'a', path_a) ||
        !spiffs_kv_slot_path(key, key_length_bytes, 'b', path_b)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct spiffs_kv_slot slot_a =
        spiffs_kv_inspect_slot(adapter, path_a, adapter->slot_records[SPIFFS_KV_SLOT_A]);
    const struct spiffs_kv_slot slot_b =
        spiffs_kv_inspect_slot(adapter, path_b, adapter->slot_records[SPIFFS_KV_SLOT_B]);
    const char current = spiffs_kv_current_slot(&slot_a, &slot_b);
    if (current == '\0') {
        if (spiffs_kv_delete_slot(adapter, path_a, slot_a.state) != KV_STATUS_OK ||
            spiffs_kv_delete_slot(adapter, path_b, slot_b.state) != KV_STATUS_OK) {
            return KV_STATUS_IO_ERROR;
        }
        return KV_STATUS_NOT_FOUND;
    }
    const bool current_is_a = current == 'a';
    if (spiffs_kv_delete_slot(adapter, current_is_a ? path_b : path_a,
                              current_is_a ? slot_b.state : slot_a.state) != KV_STATUS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    return spiffs_kv_delete_slot(adapter, current_is_a ? path_a : path_b,
                                 current_is_a ? slot_a.state : slot_b.state);
}

/* Each file is closed after its write and the library writes through, so there is nothing to flush.
 */
static enum kv_status spiffs_kv_sync(void *context)
{
    const struct spiffs_kv *adapter = context;
    return adapter != NULL && adapter->mounted ? KV_STATUS_OK : KV_STATUS_INVALID_ARGUMENT;
}

static enum kv_status spiffs_kv_reopen(void *context)
{
    struct spiffs_kv *adapter = context;
    if (adapter == NULL || !adapter->mounted) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    SPIFFS_unmount(&adapter->filesystem);
    adapter->mounted = false;
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->device, &interrupted) != FSIM_STATUS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    if (interrupted && fsim_device_reopen(adapter->device) != FSIM_STATUS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    return spiffs_kv_mount_checked(adapter) == SPIFFS_KV_STATUS_OK ? KV_STATUS_OK
                                                                   : KV_STATUS_IO_ERROR;
}

/* SPIFFS_gc_quick with no free page allowed erases the first block whose entries are all deleted.
 * It returns SPIFFS_ERR_NO_DELETED_BLOCKS when no block qualifies, which is a collection that found
 * nothing to reclaim and not a failure. */
static enum kv_status spiffs_kv_collect(void *context)
{
    struct spiffs_kv *adapter = context;
    if (adapter == NULL || !adapter->mounted) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const s32_t result = SPIFFS_gc_quick(&adapter->filesystem, 0U);
    return result == SPIFFS_OK || result == SPIFFS_ERR_NO_DELETED_BLOCKS ? KV_STATUS_OK
                                                                         : KV_STATUS_IO_ERROR;
}

static const struct kv_maintenance spiffs_kv_maintenance = {.collect = spiffs_kv_collect};

struct kv_store spiffs_kv_as_store(struct spiffs_kv *adapter)
{
    const struct kv_store store = {.context = adapter,
                                   .put = spiffs_kv_put,
                                   .get = spiffs_kv_get,
                                   .remove = spiffs_kv_remove,
                                   .sync = spiffs_kv_sync,
                                   .reopen = spiffs_kv_reopen,
                                   .maintenance = &spiffs_kv_maintenance};
    return store;
}
