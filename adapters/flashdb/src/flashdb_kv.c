#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <fal_cfg.h>
#include <flashdb.h>
#include <flashdb_kv/flashdb_kv.h>

#include "flashdb_kv_internal.h"

enum { FLASHDB_KV_NAME_CAPACITY = (2 * FLASHDB_KV_MAX_KEY_BYTES) + 1 };

/* A key byte is written as two hexadecimal digits of four bits each. */
#define FLASHDB_KV_HEX_DIGIT_BITS 4U
#define FLASHDB_KV_HEX_DIGIT_MASK 0x0FU

#define FLASHDB_KV_DATABASE_NAME "flashdb"

/* The layouts of the adapter, each programmed in units of FLASHDB_KV_PROGRAM_UNIT_BYTES: 16 sectors
 * of 4096 bytes and the 4 sectors of 16,384 bytes of an STM32F407 board, which use the partition of
 * 65,536 bytes, and the 7 sectors of 131,072 bytes of the other STM32F407 board, which use the
 * partition of 917,504 bytes. */
#define FLASHDB_KV_STANDARD_SECTOR_SIZE_BYTES       4096U
#define FLASHDB_KV_STANDARD_SECTOR_COUNT            16U
#define FLASHDB_KV_STM32F407_16K_SECTOR_SIZE_BYTES  16384U
#define FLASHDB_KV_STM32F407_16K_SECTOR_COUNT       4U
#define FLASHDB_KV_STM32F407_128K_SECTOR_SIZE_BYTES 131072U
#define FLASHDB_KV_STM32F407_128K_SECTOR_COUNT      7U
/* The program unit of the layouts is the write granularity in whole bytes: one byte for one-bit NOR
 * programs, and four bytes for a 32-bit word. */
#define FLASHDB_KV_PROGRAM_UNIT_BYTES ((FDB_WRITE_GRAN + 7U) / 8U)

struct flashdb_kv {
    struct fsim_device *device;
    struct fsim_geometry geometry;
    const char *partition_name;
    struct fdb_kvdb kvdb;
    struct fdb_default_kv default_values;
    struct fdb_default_kv_node default_nodes[FLASHDB_KV_MAX_DEFAULT_VALUES];
    char default_names[FLASHDB_KV_MAX_DEFAULT_VALUES][FLASHDB_KV_NAME_CAPACITY];
    bool database_open;
};

/* Set while an adapter is alive. The Flash Abstraction Layer calls the device operations below
 * without a context pointer, so they reach the flash through this binding. */
static struct flashdb_kv *flashdb_bound_adapter = NULL;

static int flashdb_fal_init(void)
{
    return 0;
}

/* Sets the first `size_bytes` bytes of `buffer` to zero. Does nothing for a NULL buffer. */
static void flashdb_zero_fill(uint8_t *buffer, size_t size_bytes)
{
    if (buffer != NULL) {
        memset(buffer, 0, size_bytes);
    }
}

int flashdb_fal_read(long offset, uint8_t *buffer, size_t size_bytes)
{
    if (flashdb_bound_adapter == NULL || offset < 0) {
        flashdb_zero_fill(buffer, size_bytes);
        return -1;
    }
    if (fsim_read(flashdb_bound_adapter->device, (size_t)offset, buffer, size_bytes) ==
        FSIM_STATUS_OK) {
        return 0;
    }
    flashdb_zero_fill(buffer, size_bytes);
    return -1;
}

static int flashdb_fal_write(long offset, const uint8_t *buffer, size_t size_bytes)
{
    if (flashdb_bound_adapter == NULL || offset < 0) {
        return -1;
    }
    return fsim_program(flashdb_bound_adapter->device, (size_t)offset, buffer, size_bytes) ==
                   FSIM_STATUS_OK
               ? 0
               : -1;
}

/* Erases every sector covered by the range. FlashDB always passes whole sectors. */
static int flashdb_fal_erase(long offset, size_t size_bytes)
{
    if (flashdb_bound_adapter == NULL || offset < 0) {
        return -1;
    }
    const size_t sector_bytes = flashdb_bound_adapter->geometry.sector_size_bytes;
    const size_t device_bytes = sector_bytes * flashdb_bound_adapter->geometry.sector_count;
    const size_t start = (size_t)offset;
    if (start > device_bytes || start % sector_bytes != 0U || size_bytes % sector_bytes != 0U ||
        size_bytes > device_bytes - start) {
        return -1;
    }
    for (size_t sector = start / sector_bytes; sector < (start + size_bytes) / sector_bytes;
         ++sector) {
        if (fsim_erase_sector(flashdb_bound_adapter->device, sector) != FSIM_STATUS_OK) {
            return -1;
        }
    }
    return 0;
}

struct fal_flash_dev flashdb_fal_flash_device = {
    .name = FLASHDB_KV_FLASH_DEVICE_NAME,
    .addr = 0U,
    .len = FLASHDB_KV_LARGE_PARTITION_LENGTH_BYTES,
    .blk_size = FLASHDB_KV_BLOCK_SIZE_BYTES,
    .ops = {.init = flashdb_fal_init,
            .read = flashdb_fal_read,
            .write = flashdb_fal_write,
            .erase = flashdb_fal_erase},
    /* The library does not read this field; FDB_WRITE_GRAN sets the record layout. */
    .write_gran = FDB_WRITE_GRAN,
};

/* Returns true for the layouts of the adapter: one program unit per byte, and 16 sectors of 4096
 * bytes, 4 sectors of 16,384 bytes or 7 sectors of 131,072 bytes. */
static bool flashdb_layout_is_supported(const struct fsim_geometry *geometry)
{
    const size_t sector_bytes = geometry->sector_size_bytes;
    const size_t sector_count = geometry->sector_count;
    if (geometry->program_unit_bytes != FLASHDB_KV_PROGRAM_UNIT_BYTES) {
        return false;
    }
    return (sector_bytes == FLASHDB_KV_STANDARD_SECTOR_SIZE_BYTES &&
            sector_count == FLASHDB_KV_STANDARD_SECTOR_COUNT) ||
           (sector_bytes == FLASHDB_KV_STM32F407_16K_SECTOR_SIZE_BYTES &&
            sector_count == FLASHDB_KV_STM32F407_16K_SECTOR_COUNT) ||
           (sector_bytes == FLASHDB_KV_STM32F407_128K_SECTOR_SIZE_BYTES &&
            sector_count == FLASHDB_KV_STM32F407_128K_SECTOR_COUNT);
}

/* Returns the name of the partition of the Flash Abstraction Layer's table whose length is
 * `device_bytes`, or NULL when no partition has that length. Initializes the Flash Abstraction
 * Layer first, as the library does when it opens a database, so that the table is available. */
static const char *flashdb_partition_name_of_length(size_t device_bytes)
{
    size_t partition_count = 0U;
    if (fal_init() <= 0) {
        return NULL;
    }
    const struct fal_partition *table = fal_get_partition_table(&partition_count);
    for (size_t index = 0U; index < partition_count; ++index) {
        if (table[index].len == device_bytes) {
            return table[index].name;
        }
    }
    return NULL;
}

bool flashdb_kv_supports_geometry(const struct fsim_geometry *geometry)
{
    return geometry != NULL && flashdb_layout_is_supported(geometry);
}

static bool flashdb_fill_defaults(struct flashdb_kv *adapter,
                                  const struct flashdb_kv_default *defaults, size_t default_count);

enum flashdb_kv_status flashdb_kv_create_with_defaults(struct fsim_device *device,
                                                       const struct flashdb_kv_default *defaults,
                                                       size_t default_count,
                                                       struct flashdb_kv **adapter_out)
{
    if (adapter_out == NULL) {
        return FLASHDB_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    if (device == NULL) {
        return FLASHDB_KV_STATUS_INVALID_ARGUMENT;
    }
    if (flashdb_bound_adapter != NULL) {
        return FLASHDB_KV_STATUS_BUSY;
    }
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    if (fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK) {
        return FLASHDB_KV_STATUS_DEVICE_ERROR;
    }
    if (!flashdb_kv_supports_geometry(&geometry)) {
        return FLASHDB_KV_STATUS_INVALID_ARGUMENT;
    }
    const char *partition_name =
        flashdb_partition_name_of_length(geometry.sector_size_bytes * geometry.sector_count);
    if (partition_name == NULL) {
        return FLASHDB_KV_STATUS_INVALID_ARGUMENT;
    }
    struct flashdb_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return FLASHDB_KV_STATUS_NO_MEMORY;
    }
    if (!flashdb_fill_defaults(adapter, defaults, default_count)) {
        free(adapter);
        return FLASHDB_KV_STATUS_INVALID_ARGUMENT;
    }
    adapter->device = device;
    adapter->geometry = geometry;
    adapter->partition_name = partition_name;
    flashdb_bound_adapter = adapter;
    *adapter_out = adapter;
    return FLASHDB_KV_STATUS_OK;
}

/* Creates an adapter without default values. */
enum flashdb_kv_status flashdb_kv_create(struct fsim_device *device,
                                         struct flashdb_kv **adapter_out)
{
    return flashdb_kv_create_with_defaults(device, NULL, 0U, adapter_out);
}

/* Initializes the database from a zeroed state, so no field left by an earlier open can affect this
 * one. The database's sector is the sector of the device, which the layouts keep at 131,072 bytes
 * or less. */
static enum flashdb_kv_status flashdb_open(struct flashdb_kv *adapter)
{
    memset(&adapter->kvdb, 0, sizeof(adapter->kvdb));
    uint32_t sector_size_bytes = (uint32_t)adapter->geometry.sector_size_bytes;
    fdb_kvdb_control(&adapter->kvdb, FDB_KVDB_CTRL_SET_SEC_SIZE, &sector_size_bytes);
    if (fdb_kvdb_init(&adapter->kvdb, FLASHDB_KV_DATABASE_NAME, adapter->partition_name,
                      &adapter->default_values, NULL) != FDB_NO_ERR) {
        return FLASHDB_KV_STATUS_LIBRARY_ERROR;
    }
    adapter->database_open = true;
    return FLASHDB_KV_STATUS_OK;
}

enum flashdb_kv_status flashdb_kv_format(struct flashdb_kv *adapter)
{
    if (adapter == NULL || adapter->database_open) {
        return FLASHDB_KV_STATUS_INVALID_ARGUMENT;
    }
    for (size_t sector = 0U; sector < adapter->geometry.sector_count; ++sector) {
        if (fsim_erase_sector(adapter->device, sector) != FSIM_STATUS_OK) {
            return FLASHDB_KV_STATUS_DEVICE_ERROR;
        }
    }
    return flashdb_open(adapter);
}

enum flashdb_kv_status flashdb_kv_mount(struct flashdb_kv *adapter)
{
    if (adapter == NULL || adapter->database_open) {
        return FLASHDB_KV_STATUS_INVALID_ARGUMENT;
    }
    return flashdb_open(adapter);
}

void flashdb_kv_destroy(struct flashdb_kv *adapter)
{
    if (adapter == NULL) {
        return;
    }
    /* The database state lives in the adapter, which is freed here, so the library needs no close.
     */
    if (flashdb_bound_adapter == adapter) {
        flashdb_bound_adapter = NULL;
    }
    free(adapter);
}

enum flashdb_kv_status flashdb_kv_suspend(const struct flashdb_kv *adapter)
{
    if (adapter == NULL || flashdb_bound_adapter != adapter) {
        return FLASHDB_KV_STATUS_INVALID_ARGUMENT;
    }
    flashdb_bound_adapter = NULL;
    return FLASHDB_KV_STATUS_OK;
}

enum flashdb_kv_status flashdb_kv_resume(struct flashdb_kv *adapter)
{
    if (adapter == NULL) {
        return FLASHDB_KV_STATUS_INVALID_ARGUMENT;
    }
    if (flashdb_bound_adapter != NULL && flashdb_bound_adapter != adapter) {
        return FLASHDB_KV_STATUS_BUSY;
    }
    flashdb_bound_adapter = adapter;
    return FLASHDB_KV_STATUS_OK;
}

/* Writes the key bytes as lowercase hexadecimal. Returns false for empty or oversized keys. */
static bool flashdb_encode_name(const uint8_t *key, size_t key_length_bytes,
                                char name[FLASHDB_KV_NAME_CAPACITY])
{
    static const char digits[] = "0123456789abcdef";
    if (key == NULL || key_length_bytes == 0U || key_length_bytes > FLASHDB_KV_MAX_KEY_BYTES) {
        return false;
    }
    for (size_t index = 0U; index < key_length_bytes; ++index) {
        name[2U * index] = digits[(size_t)(key[index] >> FLASHDB_KV_HEX_DIGIT_BITS)];
        name[(2U * index) + 1U] = digits[(size_t)(key[index] & FLASHDB_KV_HEX_DIGIT_MASK)];
    }
    name[2U * key_length_bytes] = '\0';
    return true;
}

/* Returns true when an earlier default of the adapter has the same name as default `index`. */
static bool flashdb_name_is_repeated(const struct flashdb_kv *adapter, size_t index)
{
    for (size_t earlier = 0U; earlier < index; ++earlier) {
        if (strcmp(adapter->default_names[earlier], adapter->default_names[index]) == 0) {
            return true;
        }
    }
    return false;
}

/* Copies the defaults into the adapter: each key becomes a hexadecimal KVDB name, and each default
 * becomes one node of the library's default list. A value is not copied; the library reads it where
 * the caller keeps it, so the pointer takes the library's void * type. Returns false for a NULL
 * list with a count, a count above FLASHDB_KV_MAX_DEFAULT_VALUES, a key that flashdb_encode_name
 * refuses, an empty or NULL value, or a key that an earlier default has. */
static bool flashdb_fill_defaults(struct flashdb_kv *adapter,
                                  const struct flashdb_kv_default *defaults, size_t default_count)
{
    if (default_count > FLASHDB_KV_MAX_DEFAULT_VALUES || (defaults == NULL && default_count > 0U)) {
        return false;
    }
    for (size_t index = 0U; index < default_count; ++index) {
        const struct flashdb_kv_default *source = &defaults[index];
        if (!flashdb_encode_name(source->key, source->key_length_bytes,
                                 adapter->default_names[index]) ||
            source->value == NULL || source->value_length_bytes == 0U ||
            flashdb_name_is_repeated(adapter, index)) {
            return false;
        }
        adapter->default_nodes[index].key = adapter->default_names[index];
        adapter->default_nodes[index].value = (void *)source->value;
        adapter->default_nodes[index].value_len = source->value_length_bytes;
    }
    adapter->default_values.kvs = adapter->default_nodes;
    adapter->default_values.num = default_count;
    return true;
}

/* Reports whether a power cut has interrupted the device and the device has not been reopened
 * since. A failed query counts as interrupted. */
static bool flashdb_device_interrupted(const struct flashdb_kv *adapter)
{
    bool interrupted = false;
    return fsim_device_is_interrupted(adapter->device, &interrupted) != FSIM_STATUS_OK ||
           interrupted;
}

/* A put that ends while the device is interrupted reports IO_ERROR, whatever the library returned.
 * The library turns a failed read in its sector scan into a full store, so the interruption would
 * otherwise appear as NO_SPACE. */
static enum kv_status flashdb_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                  const uint8_t *value, size_t value_length_bytes)
{
    struct flashdb_kv *adapter = context;
    char name[FLASHDB_KV_NAME_CAPACITY];
    if (adapter == NULL || !adapter->database_open ||
        !flashdb_encode_name(key, key_length_bytes, name) || value == NULL ||
        value_length_bytes == 0U) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    struct fdb_blob blob_storage;
    fdb_blob_t blob = fdb_blob_make(&blob_storage, value, value_length_bytes);
    const fdb_err_t result = fdb_kv_set_blob(&adapter->kvdb, name, blob);
    if (flashdb_device_interrupted(adapter)) {
        return KV_STATUS_IO_ERROR;
    }
    switch (result) {
    case FDB_NO_ERR:
        return KV_STATUS_OK;
    case FDB_SAVED_FULL:
        return KV_STATUS_NO_SPACE;
    default:
        return KV_STATUS_IO_ERROR;
    }
}

/* Maps a lookup that found no entry to its status. The library returns NULL both for an absent key
 * and for a failed flash read, so the device state tells the two apart. */
static enum kv_status flashdb_lookup_failure(const struct flashdb_kv *adapter)
{
    return flashdb_device_interrupted(adapter) ? KV_STATUS_IO_ERROR : KV_STATUS_NOT_FOUND;
}

/* Finds the key with one library lookup and copies the value from the address that the lookup
 * found. The lookup checks the record's CRC32 but keeps none of the bytes it read, so the copy
 * reads the value from flash again; the library offers no call that returns the checked bytes. A
 * failed read leaves `value` unchanged: FlashDB reads the value with one flash read, and fsim_read
 * writes nothing when it fails. The library reports a key from its cache as found even when the
 * record there does not check, and it then leaves the length and the address of the value unset.
 * The get reports such a record as IO_ERROR. */
static enum kv_status flashdb_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                  uint8_t *value, size_t value_capacity_bytes,
                                  size_t *value_length_out)
{
    struct flashdb_kv *adapter = context;
    char name[FLASHDB_KV_NAME_CAPACITY];
    if (adapter == NULL || !adapter->database_open ||
        !flashdb_encode_name(key, key_length_bytes, name) || value_length_out == NULL ||
        (value == NULL && value_capacity_bytes > 0U)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    struct fdb_kv stored;
    if (fdb_kv_get_obj(&adapter->kvdb, name, &stored) == NULL) {
        return flashdb_lookup_failure(adapter);
    }
    if (!stored.crc_is_ok) {
        return KV_STATUS_IO_ERROR;
    }
    if (stored.value_len > value_capacity_bytes) {
        return KV_STATUS_BUFFER_TOO_SMALL;
    }
    struct fdb_blob blob_storage;
    fdb_blob_t blob =
        fdb_kv_to_blob(&stored, fdb_blob_make(&blob_storage, value, stored.value_len));
    if (fdb_blob_read(&adapter->kvdb.parent, blob) != stored.value_len) {
        return KV_STATUS_IO_ERROR;
    }
    *value_length_out = stored.value_len;
    return KV_STATUS_OK;
}

static enum kv_status flashdb_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    struct flashdb_kv *adapter = context;
    char name[FLASHDB_KV_NAME_CAPACITY];
    if (adapter == NULL || !adapter->database_open ||
        !flashdb_encode_name(key, key_length_bytes, name)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    struct fdb_kv stored;
    if (fdb_kv_get_obj(&adapter->kvdb, name, &stored) == NULL) {
        return flashdb_lookup_failure(adapter);
    }
    return fdb_kv_del(&adapter->kvdb, name) == FDB_NO_ERR ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

/* FlashDB writes each change to the flash before the call returns, so there is nothing to flush. */
static enum kv_status flashdb_sync(void *context)
{
    const struct flashdb_kv *adapter = context;
    return adapter != NULL && adapter->database_open ? KV_STATUS_OK : KV_STATUS_INVALID_ARGUMENT;
}

static enum kv_status flashdb_reopen(void *context)
{
    struct flashdb_kv *adapter = context;
    if (adapter == NULL || !adapter->database_open) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (fdb_kvdb_deinit(&adapter->kvdb) != FDB_NO_ERR) {
        return KV_STATUS_IO_ERROR;
    }
    adapter->database_open = false;
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->device, &interrupted) != FSIM_STATUS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    if (interrupted && fsim_device_reopen(adapter->device) != FSIM_STATUS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    return flashdb_open(adapter) == FLASHDB_KV_STATUS_OK ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

struct kv_store flashdb_kv_as_store(struct flashdb_kv *adapter)
{
    const struct kv_store store = {.context = adapter,
                                   .put = flashdb_put,
                                   .get = flashdb_get,
                                   .remove = flashdb_remove,
                                   .sync = flashdb_sync,
                                   .reopen = flashdb_reopen};
    return store;
}
