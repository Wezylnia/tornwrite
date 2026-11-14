#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <levelx_kv/levelx_kv.h>

#include "flash_driver.h"

_Static_assert(LEVELX_FLASH_SECTOR_BYTES == LEVELX_KV_SECTOR_BYTES,
               "a logical sector of LevelX is the sector of the adapter");

#define LEVELX_KV_ERASED_BYTE   0xFFU
#define LEVELX_KV_BITS_PER_BYTE 8U
/* The driver moves 4-byte words, so a unit of the flash must divide 4 bytes. */
#define LEVELX_KV_WORD_BYTES LEVELX_FLASH_WORD_BYTES

struct levelx_kv {
    struct levelx_flash_driver driver;
    LX_NOR_FLASH nor_flash;
    bool opened;
    ULONG sector_words[LX_NOR_SECTOR_SIZE];
    uint8_t sector_bytes[LEVELX_KV_SECTOR_BYTES];
};

static bool levelx_kv_unit_fits_word(size_t unit_bytes)
{
    return unit_bytes != 0U && (LEVELX_KV_WORD_BYTES % unit_bytes) == 0U;
}

static bool levelx_kv_geometry_is_supported(const struct fsim_geometry *geometry)
{
    return levelx_kv_unit_fits_word(geometry->read_unit_bytes) &&
           levelx_kv_unit_fits_word(geometry->program_unit_bytes) &&
           geometry->sector_size_bytes >= LEVELX_KV_MIN_SECTOR_BYTES &&
           geometry->sector_size_bytes % LEVELX_KV_WORD_BYTES == 0U &&
           geometry->sector_size_bytes / LEVELX_KV_WORD_BYTES <= UINT32_MAX &&
           geometry->sector_count >= LEVELX_KV_MIN_SECTOR_COUNT &&
           geometry->sector_count <= UINT32_MAX;
}

enum levelx_kv_status levelx_kv_create(struct fsim_device *device, struct levelx_kv **adapter_out)
{
    if (adapter_out == NULL) {
        return LEVELX_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    if (device == NULL || fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK ||
        !levelx_kv_geometry_is_supported(&geometry)) {
        return LEVELX_KV_STATUS_INVALID_ARGUMENT;
    }
    struct levelx_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return LEVELX_KV_STATUS_NO_MEMORY;
    }
    adapter->driver.flash = device;
    adapter->driver.sector_size_bytes = geometry.sector_size_bytes;
    adapter->driver.sector_count = geometry.sector_count;
    *adapter_out = adapter;
    return LEVELX_KV_STATUS_OK;
}

/* Closes LevelX when it is open. Closing only unlinks the instance from the library's list of open
 * instances; it touches no flash. */
static void levelx_kv_close(struct levelx_kv *adapter)
{
    if (adapter->opened) {
        (void)lx_nor_flash_close(&adapter->nor_flash);
        adapter->opened = false;
    }
}

enum levelx_kv_status levelx_kv_mount(struct levelx_kv *adapter)
{
    if (adapter == NULL) {
        return LEVELX_KV_STATUS_INVALID_ARGUMENT;
    }
    levelx_kv_close(adapter);
    const UINT status = lx_nor_flash_open_extended(
        &adapter->nor_flash, "flashsim", levelx_flash_driver_initialize, &adapter->driver);
    if (status != LX_SUCCESS) {
        return LEVELX_KV_STATUS_LIBRARY_ERROR;
    }
    adapter->opened = true;
    return LEVELX_KV_STATUS_OK;
}

enum levelx_kv_status levelx_kv_format(struct levelx_kv *adapter)
{
    if (adapter == NULL) {
        return LEVELX_KV_STATUS_INVALID_ARGUMENT;
    }
    levelx_kv_close(adapter);
    for (size_t sector = 0U; sector < adapter->driver.sector_count; ++sector) {
        if (fsim_erase_sector(adapter->driver.flash, sector) != FSIM_STATUS_OK) {
            return LEVELX_KV_STATUS_LIBRARY_ERROR;
        }
    }
    return levelx_kv_mount(adapter);
}

void levelx_kv_destroy(struct levelx_kv *adapter)
{
    if (adapter == NULL) {
        return;
    }
    levelx_kv_close(adapter);
    free(adapter);
}

/* Reads a key as the number of its logical sector. Returns false for a key of another length or a
 * number above the largest logical sector. */
static bool levelx_kv_sector_number(const uint8_t *key, size_t key_length, ULONG *number_out)
{
    if (key == NULL || key_length != LEVELX_KV_KEY_BYTES) {
        return false;
    }
    ULONG number = 0U;
    for (size_t index = key_length; index > 0U; --index) {
        number = (number << LEVELX_KV_BITS_PER_BYTE) | key[index - 1U];
    }
    if (number > LEVELX_KV_MAX_KEY_NUMBER) {
        return false;
    }
    *number_out = number;
    return true;
}

/* Maps the status of a library call to a kv status. A call that ran while the device was
 * interrupted is an IO_ERROR whatever it returned, because LevelX does not report every driver
 * failure. */
static enum kv_status levelx_kv_result(const struct levelx_kv *adapter, UINT status)
{
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->driver.flash, &interrupted) != FSIM_STATUS_OK ||
        interrupted) {
        return KV_STATUS_IO_ERROR;
    }
    if (status == LX_SUCCESS) {
        return KV_STATUS_OK;
    }
    return status == LX_NO_SECTORS ? KV_STATUS_NO_SPACE : KV_STATUS_IO_ERROR;
}

/* Builds the logical sector of a value in the adapter's buffers: the length, the value, then
 * erased bytes. */
static void levelx_kv_encode_sector(struct levelx_kv *adapter, const uint8_t *value,
                                    size_t value_length)
{
    memset(adapter->sector_bytes, LEVELX_KV_ERASED_BYTE, sizeof(adapter->sector_bytes));
    for (size_t index = 0U; index < LEVELX_KV_LENGTH_BYTES; ++index) {
        adapter->sector_bytes[index] = (uint8_t)(value_length >> (index * LEVELX_KV_BITS_PER_BYTE));
    }
    memcpy(&adapter->sector_bytes[LEVELX_KV_LENGTH_BYTES], value, value_length);
    levelx_flash_decode_words(adapter->sector_bytes, LX_NOR_SECTOR_SIZE, adapter->sector_words);
}

static enum kv_status levelx_kv_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                    const uint8_t *value, size_t value_length_bytes)
{
    struct levelx_kv *adapter = context;
    ULONG sector = 0U;
    if (adapter == NULL || value == NULL || value_length_bytes == 0U ||
        value_length_bytes > LEVELX_KV_MAX_VALUE_BYTES ||
        !levelx_kv_sector_number(key, key_length_bytes, &sector)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    levelx_kv_encode_sector(adapter, value, value_length_bytes);
    return levelx_kv_result(
        adapter, lx_nor_flash_sector_write(&adapter->nor_flash, sector, adapter->sector_words));
}

/* Reports whether LevelX maps `sector`, with the library's own search. A search that ran while the
 * device was interrupted is IO_ERROR. */
static enum kv_status levelx_kv_find(struct levelx_kv *adapter, ULONG sector)
{
    ULONG *map_entry = NULL;
    ULONG *sector_address = NULL;
    (void)_lx_nor_flash_logical_sector_find(&adapter->nor_flash, sector, LX_FALSE, &map_entry,
                                            &sector_address);
    const enum kv_status status = levelx_kv_result(adapter, LX_SUCCESS);
    if (status != KV_STATUS_OK) {
        return status;
    }
    return map_entry == NULL ? KV_STATUS_NOT_FOUND : KV_STATUS_OK;
}

/* Reads the logical sector into the adapter's buffers and sets `length_out` to the value length. */
static enum kv_status levelx_kv_read(struct levelx_kv *adapter, ULONG sector, size_t *length_out)
{
    enum kv_status status = levelx_kv_find(adapter, sector);
    if (status != KV_STATUS_OK) {
        return status;
    }
    status = levelx_kv_result(
        adapter, lx_nor_flash_sector_read(&adapter->nor_flash, sector, adapter->sector_words));
    if (status != KV_STATUS_OK) {
        return status;
    }
    levelx_flash_encode_words(adapter->sector_words, LX_NOR_SECTOR_SIZE, adapter->sector_bytes);
    size_t length = 0U;
    for (size_t index = LEVELX_KV_LENGTH_BYTES; index > 0U; --index) {
        length = (length << LEVELX_KV_BITS_PER_BYTE) | adapter->sector_bytes[index - 1U];
    }
    if (length == 0U || length > LEVELX_KV_MAX_VALUE_BYTES) {
        return KV_STATUS_IO_ERROR;
    }
    *length_out = length;
    return KV_STATUS_OK;
}

static enum kv_status levelx_kv_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                    uint8_t *value, size_t value_capacity_bytes,
                                    size_t *value_length_out)
{
    struct levelx_kv *adapter = context;
    ULONG sector = 0U;
    if (adapter == NULL || value_length_out == NULL ||
        (value == NULL && value_capacity_bytes > 0U) ||
        !levelx_kv_sector_number(key, key_length_bytes, &sector)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    size_t length = 0U;
    const enum kv_status status = levelx_kv_read(adapter, sector, &length);
    if (status != KV_STATUS_OK) {
        return status;
    }
    if (value == NULL || length > value_capacity_bytes) {
        return KV_STATUS_BUFFER_TOO_SMALL;
    }
    memcpy(value, &adapter->sector_bytes[LEVELX_KV_LENGTH_BYTES], length);
    *value_length_out = length;
    return KV_STATUS_OK;
}

static enum kv_status levelx_kv_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    struct levelx_kv *adapter = context;
    ULONG sector = 0U;
    if (adapter == NULL || !levelx_kv_sector_number(key, key_length_bytes, &sector)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const enum kv_status status = levelx_kv_find(adapter, sector);
    if (status != KV_STATUS_OK) {
        return status;
    }
    return levelx_kv_result(adapter, lx_nor_flash_sector_release(&adapter->nor_flash, sector));
}

static enum kv_status levelx_kv_collect(void *context)
{
    struct levelx_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return levelx_kv_result(adapter, lx_nor_flash_defragment(&adapter->nor_flash));
}

static enum kv_status levelx_kv_sync(void *context)
{
    return context == NULL ? KV_STATUS_INVALID_ARGUMENT : KV_STATUS_OK;
}

static enum kv_status levelx_kv_reopen(void *context)
{
    struct levelx_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->driver.flash, &interrupted) != FSIM_STATUS_OK ||
        (interrupted && fsim_device_reopen(adapter->driver.flash) != FSIM_STATUS_OK)) {
        return KV_STATUS_IO_ERROR;
    }
    return levelx_kv_mount(adapter) == LEVELX_KV_STATUS_OK ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

static const struct kv_maintenance levelx_kv_maintenance = {.collect = levelx_kv_collect};

struct kv_store levelx_kv_as_store(struct levelx_kv *adapter)
{
    return (struct kv_store){
        .context = adapter,
        .put = levelx_kv_put,
        .get = levelx_kv_get,
        .remove = levelx_kv_remove,
        .sync = levelx_kv_sync,
        .reopen = levelx_kv_reopen,
        .maintenance = &levelx_kv_maintenance,
    };
}
