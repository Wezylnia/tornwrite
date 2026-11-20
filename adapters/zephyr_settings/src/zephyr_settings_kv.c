#include <assert.h>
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
#define ZEPHYR_SETTINGS_KV_NAME_CAPACITY    (ZEPHYR_SETTINGS_KV_NAME_BYTES + 1U)
#define ZEPHYR_SETTINGS_KV_NIBBLE_BITS      4U
#define ZEPHYR_SETTINGS_KV_NIBBLE_MASK      0x0FU
#define ZEPHYR_SETTINGS_KV_HEX_LETTER_VALUE 10

/* The capacity of the loaded copy after its first growth, in entries. */
#define ZEPHYR_SETTINGS_KV_ENTRY_CAPACITY_STEP 16U

/* The magic of the FCB sectors that the store writes. The backend checks it when the store mounts.
 */
#define ZEPHYR_SETTINGS_KV_FCB_MAGIC 0x5E7F3C0DU

/* FCB keeps the sector count in a 16-bit field. */
#define ZEPHYR_SETTINGS_KV_MAX_FCB_SECTORS UINT16_MAX

/* Resets the list of load sources of the subsystem. The pinned tree declares this function in
 * settings.c only, so the adapter declares it here. */
void settings_store_init(void);

/* One live key of the loaded copy, with the value that the store holds for it. */
struct zephyr_settings_kv_entry {
    uint8_t key[ZEPHYR_SETTINGS_KV_KEY_BYTES];
    size_t value_length_bytes;
    uint8_t value[ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES];
};

struct zephyr_settings_kv {
    struct device flash;
    struct settings_fcb store;
    struct flash_sector *sectors;
    /* The live keys as the last successful call left them. The first entry_count entries are live.
     */
    struct zephyr_settings_kv_entry *entries;
    size_t entry_count;
    size_t entry_capacity;
    /* Set by a successful mount, and cleared by every mount and by destroy. */
    bool loaded;
};

/* The state of one load of the store into the loaded copy. */
struct zephyr_settings_kv_load {
    struct zephyr_settings_kv *adapter;
    enum zephyr_settings_kv_status status;
};

/* Returns true when `key` is not NULL and has the length of a key. */
static bool zephyr_settings_kv_key_is_valid(const uint8_t *key, size_t key_length_bytes)
{
    return key != NULL && key_length_bytes == ZEPHYR_SETTINGS_KV_KEY_BYTES;
}

/* Writes into `name` the settings name of `key`. Returns false for a key that is not valid. */
static bool zephyr_settings_kv_name(const uint8_t *key, size_t key_length_bytes,
                                    char name[ZEPHYR_SETTINGS_KV_NAME_CAPACITY])
{
    static const char hex_digits[] = "0123456789abcdef";
    if (!zephyr_settings_kv_key_is_valid(key, key_length_bytes)) {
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

/* Decodes one lowercase hex digit into `value_out`. Returns false for any other character. */
static bool zephyr_settings_kv_hex_value(char digit, uint8_t *value_out)
{
    if (digit >= '0' && digit <= '9') {
        *value_out = (uint8_t)(digit - '0');
        return true;
    }
    if (digit >= 'a' && digit <= 'f') {
        *value_out = (uint8_t)(digit - 'a' + ZEPHYR_SETTINGS_KV_HEX_LETTER_VALUE);
        return true;
    }
    return false;
}

/* Reads into `key` the key that the settings name `name` encodes. Returns false for a name that is
 * not the name of a key. */
static bool zephyr_settings_kv_key_from_name(const char *name,
                                             uint8_t key[ZEPHYR_SETTINGS_KV_KEY_BYTES])
{
    if (strlen(name) != ZEPHYR_SETTINGS_KV_NAME_BYTES ||
        strncmp(name, ZEPHYR_SETTINGS_KV_NAME_PREFIX, ZEPHYR_SETTINGS_KV_PREFIX_BYTES) != 0) {
        return false;
    }
    for (size_t index = 0U; index < ZEPHYR_SETTINGS_KV_KEY_BYTES; ++index) {
        const size_t digit = ZEPHYR_SETTINGS_KV_PREFIX_BYTES + (2U * index);
        uint8_t high = 0U;
        uint8_t low = 0U;
        if (!zephyr_settings_kv_hex_value(name[digit], &high) ||
            !zephyr_settings_kv_hex_value(name[digit + 1U], &low)) {
            return false;
        }
        key[index] = (uint8_t)((high << ZEPHYR_SETTINGS_KV_NIBBLE_BITS) | low);
    }
    return true;
}

/* Finds `key` in the loaded copy. Stores its index in `index_out` and returns true, or returns
 * false when the copy holds no entry for it. */
static bool zephyr_settings_kv_find(const struct zephyr_settings_kv *adapter, const uint8_t *key,
                                    size_t *index_out)
{
    for (size_t index = 0U; index < adapter->entry_count; ++index) {
        if (memcmp(adapter->entries[index].key, key, ZEPHYR_SETTINGS_KV_KEY_BYTES) == 0) {
            *index_out = index;
            return true;
        }
    }
    return false;
}

/* Makes room in the loaded copy for `key`, so that assigning it afterwards cannot fail. A key that
 * the copy already holds needs no room. Returns NO_MEMORY when the copy cannot grow. */
static enum zephyr_settings_kv_status zephyr_settings_kv_reserve(struct zephyr_settings_kv *adapter,
                                                                 const uint8_t *key)
{
    size_t index = 0U;
    if (adapter->entry_count < adapter->entry_capacity ||
        zephyr_settings_kv_find(adapter, key, &index)) {
        return ZEPHYR_SETTINGS_KV_STATUS_OK;
    }
    size_t new_capacity = ZEPHYR_SETTINGS_KV_ENTRY_CAPACITY_STEP;
    if (adapter->entry_capacity > 0U) {
        if (adapter->entry_capacity > SIZE_MAX / sizeof(*adapter->entries) / 2U) {
            return ZEPHYR_SETTINGS_KV_STATUS_NO_MEMORY;
        }
        new_capacity = 2U * adapter->entry_capacity;
    }
    struct zephyr_settings_kv_entry *grown =
        realloc(adapter->entries, new_capacity * sizeof(*adapter->entries));
    if (grown == NULL) {
        return ZEPHYR_SETTINGS_KV_STATUS_NO_MEMORY;
    }
    adapter->entries = grown;
    adapter->entry_capacity = new_capacity;
    return ZEPHYR_SETTINGS_KV_STATUS_OK;
}

/* Stores `value_length_bytes` bytes of `value` as the value of `key` in the loaded copy, replacing
 * the value that the copy holds for the key. The caller reserves room for a key that is new. */
static void zephyr_settings_kv_assign(struct zephyr_settings_kv *adapter, const uint8_t *key,
                                      const uint8_t *value, size_t value_length_bytes)
{
    size_t index = adapter->entry_count;
    if (!zephyr_settings_kv_find(adapter, key, &index)) {
        assert(adapter->entry_count < adapter->entry_capacity);
        adapter->entry_count += 1U;
        memcpy(adapter->entries[index].key, key, ZEPHYR_SETTINGS_KV_KEY_BYTES);
    }
    adapter->entries[index].value_length_bytes = value_length_bytes;
    if (value_length_bytes > 0U) {
        memcpy(adapter->entries[index].value, value, value_length_bytes);
    }
}

/* Removes the entry at `index` from the loaded copy. The last live entry takes its place. */
static void zephyr_settings_kv_remove_entry(struct zephyr_settings_kv *adapter, size_t index)
{
    adapter->entry_count -= 1U;
    if (index != adapter->entry_count) {
        adapter->entries[index] = adapter->entries[adapter->entry_count];
    }
}

/* Releases the loaded copy and marks the store as not loaded. */
static void zephyr_settings_kv_clear_copy(struct zephyr_settings_kv *adapter)
{
    free(adapter->entries);
    adapter->entries = NULL;
    adapter->entry_count = 0U;
    adapter->entry_capacity = 0U;
    adapter->loaded = false;
}

/* The callback of the load. It records each live key of the store in the loaded copy, with the
 * value that the store holds for it. Names that are not key names are skipped. The first failure is
 * kept in the load's status, and the entries after it are not recorded. */
static int zephyr_settings_kv_load_entry(const char *name, size_t len, settings_read_cb read_cb,
                                         void *read_cb_arg, void *param)
{
    struct zephyr_settings_kv_load *load = param;
    uint8_t key[ZEPHYR_SETTINGS_KV_KEY_BYTES];
    uint8_t value[ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES];
    if (load->status != ZEPHYR_SETTINGS_KV_STATUS_OK ||
        !zephyr_settings_kv_key_from_name(name, key)) {
        return 0;
    }
    if (len > ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES ||
        (len > 0U && read_cb(read_cb_arg, value, len) != (ssize_t)len)) {
        load->status = ZEPHYR_SETTINGS_KV_STATUS_LIBRARY_ERROR;
        return 0;
    }
    load->status = zephyr_settings_kv_reserve(load->adapter, key);
    if (load->status == ZEPHYR_SETTINGS_KV_STATUS_OK) {
        zephyr_settings_kv_assign(load->adapter, key, value, len);
    }
    return 0;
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

/* Returns true when a power cut interrupts the device of `adapter`, or when the device cannot
 * report its state. An interrupted device refuses every operation until it is reopened. */
static bool zephyr_settings_kv_device_is_cut(const struct zephyr_settings_kv *adapter)
{
    bool interrupted = false;
    return fsim_device_is_interrupted(adapter->flash.flash, &interrupted) != FSIM_STATUS_OK ||
           interrupted;
}

/* Loads every live key of the store into the loaded copy with one settings_load_subtree_direct
 * call. The library reports no failed read during a load, so the device state is checked after it:
 * a power cut that interrupts the load leaves the copy unloaded. */
static enum zephyr_settings_kv_status
zephyr_settings_kv_load_copy(struct zephyr_settings_kv *adapter)
{
    struct zephyr_settings_kv_load load = {adapter, ZEPHYR_SETTINGS_KV_STATUS_OK};
    /* The library returns 0 from this call, so its result carries no information. */
    (void)settings_load_subtree_direct(NULL, zephyr_settings_kv_load_entry, &load);
    if (load.status != ZEPHYR_SETTINGS_KV_STATUS_OK) {
        zephyr_settings_kv_clear_copy(adapter);
        return load.status;
    }
    if (zephyr_settings_kv_device_is_cut(adapter)) {
        zephyr_settings_kv_clear_copy(adapter);
        return ZEPHYR_SETTINGS_KV_STATUS_LIBRARY_ERROR;
    }
    adapter->loaded = true;
    return ZEPHYR_SETTINGS_KV_STATUS_OK;
}

/* The arguments and the result of a mount that runs inside a budgeted library call. */
struct zephyr_settings_kv_mount_call {
    struct zephyr_settings_kv *adapter;
    enum zephyr_settings_kv_status status;
};

/* Mounts the store on the flash as it is, with the library calls of the mount. Returns the status
 * of the mount. */
static enum zephyr_settings_kv_status
zephyr_settings_kv_mount_library(struct zephyr_settings_kv *adapter)
{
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
    return zephyr_settings_kv_load_copy(adapter);
}

/* Runs the mount's library calls as one budgeted call and stores the mount's status in the call. */
static void zephyr_settings_kv_mount_call(void *context)
{
    struct zephyr_settings_kv_mount_call *call = context;
    call->status = zephyr_settings_kv_mount_library(call->adapter);
}

enum zephyr_settings_kv_status zephyr_settings_kv_mount(struct zephyr_settings_kv *adapter)
{
    if (adapter == NULL) {
        return ZEPHYR_SETTINGS_KV_STATUS_INVALID_ARGUMENT;
    }
    zephyr_settings_kv_clear_copy(adapter);
    struct zephyr_settings_kv_mount_call call = {adapter, ZEPHYR_SETTINGS_KV_STATUS_OK};
    if (settings_flash_run_call(&adapter->flash, zephyr_settings_kv_mount_call, &call) !=
        SETTINGS_FLASH_CALL_OK) {
        zephyr_settings_kv_clear_copy(adapter);
        return ZEPHYR_SETTINGS_KV_STATUS_READ_BUDGET_EXCEEDED;
    }
    return call.status;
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
    zephyr_settings_kv_clear_copy(adapter);
    free(adapter->sectors);
    free(adapter);
}

/* The arguments and the result of one write of the settings subsystem inside a budgeted call. */
struct zephyr_settings_kv_save_call {
    const char *name;
    const uint8_t *value;
    size_t value_length_bytes;
    int rc;
};

static void zephyr_settings_kv_save_call_fn(void *context)
{
    struct zephyr_settings_kv_save_call *call = context;
    call->rc = settings_save_one(call->name, call->value, call->value_length_bytes);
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
    struct zephyr_settings_kv *adapter = context;
    if (!adapter->loaded) {
        return KV_STATUS_IO_ERROR;
    }
    /* The room is reserved before the write, so a copy that cannot grow refuses the put with the
     * flash unchanged. */
    if (zephyr_settings_kv_reserve(adapter, key) != ZEPHYR_SETTINGS_KV_STATUS_OK) {
        return KV_STATUS_NO_MEMORY;
    }
    struct zephyr_settings_kv_save_call save = {name, value, value_length_bytes, 0};
    if (settings_flash_run_call(&adapter->flash, zephyr_settings_kv_save_call_fn, &save) !=
        SETTINGS_FLASH_CALL_OK) {
        return KV_STATUS_IO_ERROR;
    }
    const int rc = save.rc;
    if (rc != 0) {
        /* The backend returns -EINVAL for every failure of the append that finds the record's
         * place: a full store, and a flash read that a power cut refused. A cut leaves the device
         * interrupted, so the full store is reported only for a device that is not cut. */
        if (rc != -EINVAL) {
            return KV_STATUS_IO_ERROR;
        }
        return zephyr_settings_kv_device_is_cut(adapter) ? KV_STATUS_IO_ERROR : KV_STATUS_NO_SPACE;
    }
    zephyr_settings_kv_assign(adapter, key, value, value_length_bytes);
    return KV_STATUS_OK;
}

static enum kv_status zephyr_settings_kv_get(void *context, const uint8_t *key,
                                             size_t key_length_bytes, uint8_t *value,
                                             size_t value_capacity_bytes, size_t *value_length_out)
{
    if (context == NULL || value_length_out == NULL ||
        (value == NULL && value_capacity_bytes > 0U) ||
        !zephyr_settings_kv_key_is_valid(key, key_length_bytes)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct zephyr_settings_kv *adapter = context;
    if (!adapter->loaded) {
        return KV_STATUS_IO_ERROR;
    }
    size_t index = 0U;
    if (!zephyr_settings_kv_find(adapter, key, &index)) {
        return KV_STATUS_NOT_FOUND;
    }
    const struct zephyr_settings_kv_entry *entry = &adapter->entries[index];
    if (entry->value_length_bytes > value_capacity_bytes) {
        return KV_STATUS_BUFFER_TOO_SMALL;
    }
    if (entry->value_length_bytes > 0U) {
        memcpy(value, entry->value, entry->value_length_bytes);
    }
    *value_length_out = entry->value_length_bytes;
    return KV_STATUS_OK;
}

/* The argument and the result of one delete of the settings subsystem inside a budgeted call. */
struct zephyr_settings_kv_delete_call {
    const char *name;
    int rc;
};

static void zephyr_settings_kv_delete_call_fn(void *context)
{
    struct zephyr_settings_kv_delete_call *call = context;
    call->rc = settings_delete(call->name);
}

static enum kv_status zephyr_settings_kv_remove(void *context, const uint8_t *key,
                                                size_t key_length_bytes)
{
    char name[ZEPHYR_SETTINGS_KV_NAME_CAPACITY];
    if (context == NULL || !zephyr_settings_kv_name(key, key_length_bytes, name)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    struct zephyr_settings_kv *adapter = context;
    if (!adapter->loaded) {
        return KV_STATUS_IO_ERROR;
    }
    size_t index = 0U;
    if (!zephyr_settings_kv_find(adapter, key, &index)) {
        return KV_STATUS_NOT_FOUND;
    }
    struct zephyr_settings_kv_delete_call delete_call = {name, 0};
    if (settings_flash_run_call(&adapter->flash, zephyr_settings_kv_delete_call_fn, &delete_call) !=
            SETTINGS_FLASH_CALL_OK ||
        delete_call.rc != 0) {
        return KV_STATUS_IO_ERROR;
    }
    zephyr_settings_kv_remove_entry(adapter, index);
    return KV_STATUS_OK;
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

bool zephyr_settings_kv_last_read_stall(const struct zephyr_settings_kv *adapter,
                                        struct zephyr_settings_kv_read_stall *stall_out)
{
    if (adapter == NULL || stall_out == NULL || !adapter->flash.stalled) {
        return false;
    }
    stall_out->budget_reads = SETTINGS_FLASH_READ_BUDGET_PER_CALL;
    stall_out->address_bytes = adapter->flash.stalled_address_bytes;
    stall_out->length_bytes = adapter->flash.stalled_length_bytes;
    return true;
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
