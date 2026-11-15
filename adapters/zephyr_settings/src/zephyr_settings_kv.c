#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <settings/settings_fcb.h>
#include <zephyr/settings/settings.h>
#include <zephyr_settings_kv/zephyr_settings_kv.h>

#include "settings_flash.h"

/* The name of a key: the prefix, then two hex digits for each byte of the key. */
#define ZEPHYR_SETTINGS_KV_NAME_PREFIX  "kv/"
#define ZEPHYR_SETTINGS_KV_PREFIX_BYTES (sizeof(ZEPHYR_SETTINGS_KV_NAME_PREFIX) - 1U)
#define ZEPHYR_SETTINGS_KV_NAME_BYTES                                                              \
    (ZEPHYR_SETTINGS_KV_PREFIX_BYTES + ((size_t)2U * ZEPHYR_SETTINGS_KV_KEY_BYTES))
#define ZEPHYR_SETTINGS_KV_NAME_CAPACITY (ZEPHYR_SETTINGS_KV_NAME_BYTES + 1U)
#define ZEPHYR_SETTINGS_KV_NIBBLE_BITS   4U
#define ZEPHYR_SETTINGS_KV_NIBBLE_MASK   0x0FU

/* The magic of the FCB sectors that the store writes. The backend checks it when the store mounts.
 */
#define ZEPHYR_SETTINGS_KV_FCB_MAGIC 0x5E7F3C0DU

/* FCB keeps the sector count in a 16-bit field. */
#define ZEPHYR_SETTINGS_KV_MAX_FCB_SECTORS UINT16_MAX

/* Resets the list of load sources of the subsystem. The pinned tree declares this function in
 * settings.c only, so the adapter declares it here. */
void settings_store_init(void);

struct zephyr_settings_kv {
    struct device flash;
    struct settings_fcb store;
    struct flash_sector *sectors;
};

/* What a search of the store finds for one name. The value is copied only when it fits. */
struct zephyr_settings_kv_lookup {
    const char *name;
    uint8_t *value;
    size_t capacity_bytes;
    size_t length_bytes;
    bool found;
    bool too_small;
    bool read_failed;
};

/* Writes into `name` the settings name of `key`. Returns false for a NULL key or a key that is not
 * ZEPHYR_SETTINGS_KV_KEY_BYTES long. */
static bool zephyr_settings_kv_name(const uint8_t *key, size_t key_length_bytes,
                                    char name[ZEPHYR_SETTINGS_KV_NAME_CAPACITY])
{
    static const char hex_digits[] = "0123456789abcdef";
    if (key == NULL || key_length_bytes != ZEPHYR_SETTINGS_KV_KEY_BYTES) {
        return false;
    }
    memcpy(name, ZEPHYR_SETTINGS_KV_NAME_PREFIX, ZEPHYR_SETTINGS_KV_PREFIX_BYTES);
    for (size_t index = 0U; index < ZEPHYR_SETTINGS_KV_KEY_BYTES; ++index) {
        const size_t digit = ZEPHYR_SETTINGS_KV_PREFIX_BYTES + (2U * index);
        name[digit] = hex_digits[key[index] >> ZEPHYR_SETTINGS_KV_NIBBLE_BITS];
        name[digit + 1U] = hex_digits[key[index] & ZEPHYR_SETTINGS_KV_NIBBLE_MASK];
    }
    name[ZEPHYR_SETTINGS_KV_NAME_BYTES] = '\0';
    return true;
}

/* The callback that the backend calls for each live entry. It records the entry with the searched
 * name: its length, and its value when the value fits in the output. */
static int zephyr_settings_kv_visit(const char *key, size_t len, settings_read_cb read_cb,
                                    void *read_cb_arg, void *param)
{
    struct zephyr_settings_kv_lookup *lookup = param;
    if (strcmp(key, lookup->name) != 0) {
        return 0;
    }
    lookup->found = true;
    lookup->length_bytes = len;
    if (len > lookup->capacity_bytes) {
        lookup->too_small = true;
        return 0;
    }
    if (len > 0U && read_cb(read_cb_arg, lookup->value, len) != (ssize_t)len) {
        lookup->read_failed = true;
    }
    return 0;
}

/* Searches the live entries of the store for the name of `lookup`. Returns false when the backend
 * fails. */
static bool zephyr_settings_kv_search(struct zephyr_settings_kv_lookup *lookup)
{
    return settings_load_subtree_direct(NULL, zephyr_settings_kv_visit, lookup) == 0;
}

enum zephyr_settings_kv_status zephyr_settings_kv_create(struct fsim_device *device,
                                                         struct zephyr_settings_kv **adapter_out)
{
    if (adapter_out == NULL) {
        return ZEPHYR_SETTINGS_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    struct zephyr_settings_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return ZEPHYR_SETTINGS_KV_STATUS_NO_MEMORY;
    }
    if (!settings_flash_device_init(device, &adapter->flash) ||
        adapter->flash.sector_count > ZEPHYR_SETTINGS_KV_MAX_FCB_SECTORS) {
        free(adapter);
        return ZEPHYR_SETTINGS_KV_STATUS_INVALID_ARGUMENT;
    }
    adapter->sectors = calloc(adapter->flash.sector_count, sizeof(*adapter->sectors));
    if (adapter->sectors == NULL) {
        free(adapter);
        return ZEPHYR_SETTINGS_KV_STATUS_NO_MEMORY;
    }
    if (!settings_flash_bind(&adapter->flash)) {
        free(adapter->sectors);
        free(adapter);
        return ZEPHYR_SETTINGS_KV_STATUS_BUSY;
    }
    *adapter_out = adapter;
    return ZEPHYR_SETTINGS_KV_STATUS_OK;
}

enum zephyr_settings_kv_status zephyr_settings_kv_mount(struct zephyr_settings_kv *adapter)
{
    if (adapter == NULL) {
        return ZEPHYR_SETTINGS_KV_STATUS_INVALID_ARGUMENT;
    }
    const size_t sector_count = adapter->flash.sector_count;
    for (size_t index = 0U; index < sector_count; ++index) {
        adapter->sectors[index].fs_off = (off_t)(index * adapter->flash.sector_size_bytes);
        adapter->sectors[index].fs_size = adapter->flash.sector_size_bytes;
    }
    settings_store_init();
    memset(&adapter->store, 0, sizeof(adapter->store));
    adapter->store.cf_fcb.f_magic = ZEPHYR_SETTINGS_KV_FCB_MAGIC;
    adapter->store.cf_fcb.f_sectors = adapter->sectors;
    adapter->store.cf_fcb.f_sector_cnt = (uint16_t)sector_count;
    if (settings_fcb_src(&adapter->store) != 0 || settings_fcb_dst(&adapter->store) != 0) {
        return ZEPHYR_SETTINGS_KV_STATUS_LIBRARY_ERROR;
    }
    /* Installs the line I/O of the backend, which takes the write block size from the store. */
    settings_mount_fcb_backend(&adapter->store);
    return ZEPHYR_SETTINGS_KV_STATUS_OK;
}

enum zephyr_settings_kv_status zephyr_settings_kv_format(struct zephyr_settings_kv *adapter)
{
    if (adapter == NULL) {
        return ZEPHYR_SETTINGS_KV_STATUS_INVALID_ARGUMENT;
    }
    for (size_t sector = 0U; sector < adapter->flash.sector_count; ++sector) {
        if (fsim_erase_sector(adapter->flash.flash, sector) != FSIM_STATUS_OK) {
            return ZEPHYR_SETTINGS_KV_STATUS_LIBRARY_ERROR;
        }
    }
    return zephyr_settings_kv_mount(adapter);
}

void zephyr_settings_kv_destroy(struct zephyr_settings_kv *adapter)
{
    if (adapter == NULL) {
        return;
    }
    settings_store_init();
    settings_dst_register(NULL);
    settings_flash_unbind(&adapter->flash);
    free(adapter->sectors);
    free(adapter);
}

/* Returns true when a power cut interrupts the device of `adapter`, or when the device cannot
 * report its state. An interrupted device refuses every operation until it is reopened. */
static bool zephyr_settings_kv_device_is_cut(const struct zephyr_settings_kv *adapter)
{
    bool interrupted = false;
    return fsim_device_is_interrupted(adapter->flash.flash, &interrupted) != FSIM_STATUS_OK ||
           interrupted;
}

static enum kv_status zephyr_settings_kv_put(void *context, const uint8_t *key,
                                             size_t key_length_bytes, const uint8_t *value,
                                             size_t value_length_bytes)
{
    char name[ZEPHYR_SETTINGS_KV_NAME_CAPACITY];
    if (context == NULL || value == NULL || value_length_bytes == 0U ||
        value_length_bytes > ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES ||
        !zephyr_settings_kv_name(key, key_length_bytes, name)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const int rc = settings_save_one(name, value, value_length_bytes);
    if (rc == 0) {
        return KV_STATUS_OK;
    }
    /* The backend returns -EINVAL for every failure of the append that finds the record's place: a
     * full store, and a flash read that a power cut refused. A cut leaves the device interrupted,
     * so the full store is reported only for a device that is not cut. */
    if (rc != -EINVAL) {
        return KV_STATUS_IO_ERROR;
    }
    const struct zephyr_settings_kv *adapter = context;
    return zephyr_settings_kv_device_is_cut(adapter) ? KV_STATUS_IO_ERROR : KV_STATUS_NO_SPACE;
}

static enum kv_status zephyr_settings_kv_get(void *context, const uint8_t *key,
                                             size_t key_length_bytes, uint8_t *value,
                                             size_t value_capacity_bytes, size_t *value_length_out)
{
    char name[ZEPHYR_SETTINGS_KV_NAME_CAPACITY];
    if (context == NULL || value_length_out == NULL ||
        (value == NULL && value_capacity_bytes > 0U) ||
        !zephyr_settings_kv_name(key, key_length_bytes, name)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    struct zephyr_settings_kv_lookup lookup = {name,  value, value_capacity_bytes, 0U, false,
                                               false, false};
    if (!zephyr_settings_kv_search(&lookup)) {
        return KV_STATUS_IO_ERROR;
    }
    if (!lookup.found) {
        return KV_STATUS_NOT_FOUND;
    }
    if (lookup.too_small) {
        return KV_STATUS_BUFFER_TOO_SMALL;
    }
    if (lookup.read_failed) {
        return KV_STATUS_IO_ERROR;
    }
    *value_length_out = lookup.length_bytes;
    return KV_STATUS_OK;
}

static enum kv_status zephyr_settings_kv_remove(void *context, const uint8_t *key,
                                                size_t key_length_bytes)
{
    char name[ZEPHYR_SETTINGS_KV_NAME_CAPACITY];
    if (context == NULL || !zephyr_settings_kv_name(key, key_length_bytes, name)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    struct zephyr_settings_kv_lookup lookup = {name, NULL, 0U, 0U, false, false, false};
    if (!zephyr_settings_kv_search(&lookup)) {
        return KV_STATUS_IO_ERROR;
    }
    if (!lookup.found) {
        return KV_STATUS_NOT_FOUND;
    }
    return settings_delete(name) == 0 ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

static enum kv_status zephyr_settings_kv_sync(void *context)
{
    return context == NULL ? KV_STATUS_INVALID_ARGUMENT : KV_STATUS_OK;
}

static enum kv_status zephyr_settings_kv_reopen(void *context)
{
    struct zephyr_settings_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->flash.flash, &interrupted) != FSIM_STATUS_OK ||
        (interrupted && fsim_device_reopen(adapter->flash.flash) != FSIM_STATUS_OK)) {
        return KV_STATUS_IO_ERROR;
    }
    return zephyr_settings_kv_mount(adapter) == ZEPHYR_SETTINGS_KV_STATUS_OK ? KV_STATUS_OK
                                                                             : KV_STATUS_IO_ERROR;
}

struct kv_store zephyr_settings_kv_as_store(struct zephyr_settings_kv *adapter)
{
    return (struct kv_store){
        .context = adapter,
        .put = zephyr_settings_kv_put,
        .get = zephyr_settings_kv_get,
        .remove = zephyr_settings_kv_remove,
        .sync = zephyr_settings_kv_sync,
        .reopen = zephyr_settings_kv_reopen,
    };
}
