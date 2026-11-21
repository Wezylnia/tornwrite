#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <lfs.h>
#include <littlefs_kv/littlefs_kv.h>

#include "littlefs_kv_internal.h"

/* The directory of the cross-pair put mode that holds the keys' files, and the prefix that names a
 * file in it. */
#define LFS_KV_VALUES_DIRECTORY "values"
#define LFS_KV_VALUES_PREFIX    LFS_KV_VALUES_DIRECTORY "/"

enum {
    LFS_KV_BLOCK_CYCLES = 100,
    LFS_KV_CACHE_SIZE_BYTES = 256,
    LFS_KV_LOOKAHEAD_SIZE_BYTES = 16,
    LFS_KV_VALUES_PREFIX_BYTES = sizeof(LFS_KV_VALUES_PREFIX) - 1U,
    LFS_KV_PATH_BYTES = LFS_KV_VALUES_PREFIX_BYTES + (LFS_KV_MAX_KEY_LENGTH_BYTES * 2U) + 2U
};

struct lfs_kv {
    struct fsim_device *device;
    struct lfs_kv_geometry geometry;
    struct lfs_config config;
    lfs_t filesystem;
    bool mounted;
    enum lfs_kv_put_mode put_mode;
    uint8_t read_buffer[LFS_KV_CACHE_SIZE_BYTES];
    uint8_t program_buffer[LFS_KV_CACHE_SIZE_BYTES];
    uint8_t lookahead_buffer[LFS_KV_LOOKAHEAD_SIZE_BYTES];
    /* get reads a value here first, so the caller's buffer changes only on success. */
    uint8_t staged_value[LFS_KV_MAX_VALUE_BYTES];
};

static struct lfs_kv *lfs_kv_from_config(const struct lfs_config *config)
{
    return config == NULL ? NULL : config->context;
}

static int lfs_kv_block_address(const struct lfs_kv *adapter, lfs_block_t block, lfs_off_t offset,
                                lfs_size_t length, size_t *address_out)
{
    if (adapter == NULL || address_out == NULL || block >= adapter->geometry.block_count ||
        offset > adapter->geometry.block_size_bytes ||
        length > adapter->geometry.block_size_bytes - offset) {
        return LFS_ERR_INVAL;
    }
    *address_out = ((size_t)block * adapter->geometry.block_size_bytes) + offset;
    return 0;
}

/* The status that a failed program or erase gives LittleFS. A worn sector that fails the operation
 * is a bad block, which the library answers by writing elsewhere; a power cut or any other failure
 * is an I/O error. */
static int lfs_kv_write_error(enum fsim_status status)
{
    return status == FSIM_STATUS_OPERATION_FAILED ? LFS_ERR_CORRUPT : LFS_ERR_IO;
}

/* Sets the first `length` bytes of `buffer` to zero. Does nothing for a NULL buffer. */
static void lfs_kv_zero_fill(void *buffer, lfs_size_t length)
{
    if (buffer != NULL) {
        memset(buffer, 0, length);
    }
}

/* Reads through the device. A refused read or an address outside the store leaves zeros in the
 * buffer. */
int lfs_kv_read_block(const struct lfs_config *config, lfs_block_t block, lfs_off_t offset,
                      void *buffer, lfs_size_t length)
{
    struct lfs_kv *adapter = lfs_kv_from_config(config);
    size_t address = 0U;
    if (buffer == NULL || lfs_kv_block_address(adapter, block, offset, length, &address) != 0) {
        lfs_kv_zero_fill(buffer, length);
        return LFS_ERR_INVAL;
    }
    if (fsim_read(adapter->device, address, buffer, length) == FSIM_STATUS_OK) {
        return 0;
    }
    lfs_kv_zero_fill(buffer, length);
    return LFS_ERR_IO;
}

static int lfs_kv_program_block(const struct lfs_config *config, lfs_block_t block,
                                lfs_off_t offset, const void *buffer, lfs_size_t length)
{
    struct lfs_kv *adapter = lfs_kv_from_config(config);
    size_t address = 0U;
    if (buffer == NULL || lfs_kv_block_address(adapter, block, offset, length, &address) != 0) {
        return LFS_ERR_INVAL;
    }
    const enum fsim_status status = fsim_program(adapter->device, address, buffer, length);
    return status == FSIM_STATUS_OK ? 0 : lfs_kv_write_error(status);
}

static int lfs_kv_erase_block(const struct lfs_config *config, lfs_block_t block)
{
    struct lfs_kv *adapter = lfs_kv_from_config(config);
    if (adapter == NULL || block >= adapter->geometry.block_count) {
        return LFS_ERR_INVAL;
    }
    const enum fsim_status status = fsim_erase_sector(adapter->device, block);
    return status == FSIM_STATUS_OK ? 0 : lfs_kv_write_error(status);
}

static int lfs_kv_sync_block(const struct lfs_config *config)
{
    return lfs_kv_from_config(config) == NULL ? LFS_ERR_INVAL : 0;
}

static bool lfs_kv_geometry_valid(const struct lfs_kv_geometry *geometry)
{
    return geometry != NULL && geometry->block_size_bytes > 0U && geometry->block_count > 0U &&
           geometry->read_size_bytes > 0U && geometry->program_size_bytes > 0U &&
           geometry->block_size_bytes <= UINT32_MAX && geometry->block_count <= UINT32_MAX &&
           geometry->read_size_bytes <= LFS_KV_CACHE_SIZE_BYTES &&
           geometry->program_size_bytes <= LFS_KV_CACHE_SIZE_BYTES &&
           (geometry->block_size_bytes % geometry->read_size_bytes) == 0U &&
           (geometry->block_size_bytes % geometry->program_size_bytes) == 0U &&
           (LFS_KV_CACHE_SIZE_BYTES % geometry->read_size_bytes) == 0U &&
           (LFS_KV_CACHE_SIZE_BYTES % geometry->program_size_bytes) == 0U &&
           (geometry->block_count <= SIZE_MAX / geometry->block_size_bytes);
}

static bool lfs_kv_geometry_fits_device(const struct fsim_device *device,
                                        const struct lfs_kv_geometry *geometry)
{
    struct fsim_geometry flash_geometry = {0U, 0U, 0U, 0U};
    if (fsim_device_get_geometry(device, &flash_geometry) != FSIM_STATUS_OK) {
        return false;
    }
    return geometry->block_size_bytes == flash_geometry.sector_size_bytes &&
           geometry->block_count <= flash_geometry.sector_count &&
           (geometry->read_size_bytes % flash_geometry.read_unit_bytes) == 0U &&
           (geometry->program_size_bytes % flash_geometry.program_unit_bytes) == 0U;
}

LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status
lfs_kv_create_with_put_mode(struct fsim_device *device, const struct lfs_kv_geometry *geometry,
                            enum lfs_kv_put_mode put_mode, struct lfs_kv **adapter_out)
{
    if (adapter_out == NULL) {
        return LFS_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    if (put_mode != LFS_KV_PUT_STAGED && put_mode != LFS_KV_PUT_IN_PLACE &&
        put_mode != LFS_KV_PUT_CROSS_PAIR) {
        return LFS_KV_STATUS_INVALID_ARGUMENT;
    }
    if (device == NULL || !lfs_kv_geometry_valid(geometry) ||
        !lfs_kv_geometry_fits_device(device, geometry)) {
        return LFS_KV_STATUS_INVALID_ARGUMENT;
    }
    struct lfs_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return LFS_KV_STATUS_NO_MEMORY;
    }
    adapter->device = device;
    adapter->put_mode = put_mode;
    adapter->geometry = *geometry;
    adapter->config.context = adapter;
    adapter->config.read = lfs_kv_read_block;
    adapter->config.prog = lfs_kv_program_block;
    adapter->config.erase = lfs_kv_erase_block;
    adapter->config.sync = lfs_kv_sync_block;
    adapter->config.read_size = (lfs_size_t)geometry->read_size_bytes;
    adapter->config.prog_size = (lfs_size_t)geometry->program_size_bytes;
    adapter->config.block_size = (lfs_size_t)geometry->block_size_bytes;
    adapter->config.block_count = (lfs_size_t)geometry->block_count;
    adapter->config.block_cycles = LFS_KV_BLOCK_CYCLES;
    adapter->config.cache_size = LFS_KV_CACHE_SIZE_BYTES;
    adapter->config.lookahead_size = LFS_KV_LOOKAHEAD_SIZE_BYTES;
    adapter->config.name_max = LFS_KV_MAX_KEY_LENGTH_BYTES * 2U + 1U;
    adapter->config.read_buffer = adapter->read_buffer;
    adapter->config.prog_buffer = adapter->program_buffer;
    adapter->config.lookahead_buffer = adapter->lookahead_buffer;
    *adapter_out = adapter;
    return LFS_KV_STATUS_OK;
}

LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status lfs_kv_create(struct fsim_device *device,
                                                           const struct lfs_kv_geometry *geometry,
                                                           struct lfs_kv **adapter_out)
{
    return lfs_kv_create_with_put_mode(device, geometry, LFS_KV_PUT_STAGED, adapter_out);
}

LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status lfs_kv_format_and_mount(struct lfs_kv *adapter)
{
    if (adapter == NULL) {
        return LFS_KV_STATUS_INVALID_ARGUMENT;
    }
    if (adapter->mounted) {
        return LFS_KV_STATUS_ALREADY_MOUNTED;
    }
    if (lfs_format(&adapter->filesystem, &adapter->config) < 0 ||
        lfs_mount(&adapter->filesystem, &adapter->config) < 0) {
        return LFS_KV_STATUS_LITTLEFS_ERROR;
    }
    if (adapter->put_mode == LFS_KV_PUT_CROSS_PAIR &&
        lfs_mkdir(&adapter->filesystem, LFS_KV_VALUES_DIRECTORY) < 0) {
        /* The unmount's own failure cannot change the error that the call reports. */
        (void)lfs_unmount(&adapter->filesystem);
        return LFS_KV_STATUS_LITTLEFS_ERROR;
    }
    adapter->mounted = true;
    return LFS_KV_STATUS_OK;
}

LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status lfs_kv_mount(struct lfs_kv *adapter)
{
    if (adapter == NULL) {
        return LFS_KV_STATUS_INVALID_ARGUMENT;
    }
    if (adapter->mounted) {
        return LFS_KV_STATUS_ALREADY_MOUNTED;
    }
    if (lfs_mount(&adapter->filesystem, &adapter->config) < 0) {
        return LFS_KV_STATUS_LITTLEFS_ERROR;
    }
    adapter->mounted = true;
    return LFS_KV_STATUS_OK;
}

/* The library's caches live in the adapter and every file is closed before its call returns, so a
 * mounted filesystem holds no other memory and freeing the adapter releases it all. */
void lfs_kv_destroy(struct lfs_kv *adapter)
{
    free(adapter);
}

static enum kv_status lfs_kv_map_error(int error)
{
    if (error == 0) {
        return KV_STATUS_OK;
    }
    if (error == LFS_ERR_NOENT) {
        return KV_STATUS_NOT_FOUND;
    }
    if (error == LFS_ERR_NOSPC) {
        return KV_STATUS_NO_SPACE;
    }
    if (error == LFS_ERR_NOMEM) {
        return KV_STATUS_NO_MEMORY;
    }
    return KV_STATUS_IO_ERROR;
}

/* Closes a file after a call on it failed. Returns the close error when the close fails, and the
 * call's failure otherwise. */
static enum kv_status lfs_kv_close_after_failure(struct lfs_kv *adapter, lfs_file_t *file,
                                                 enum kv_status failure)
{
    const int close_error = lfs_file_close(&adapter->filesystem, file);
    return close_error < 0 ? lfs_kv_map_error(close_error) : failure;
}

/* Writes into `path` the directory prefix, the one-character `prefix` and the key in lowercase
 * hexadecimal. The prefix is empty or LFS_KV_VALUES_PREFIX. Returns false for a key that is NULL,
 * empty or longer than the limit. */
static bool lfs_kv_make_path(const uint8_t *key, size_t key_length_bytes, const char *directory,
                             char prefix, char path[LFS_KV_PATH_BYTES])
{
    static const char hex[] = "0123456789abcdef";
    if (key == NULL || key_length_bytes == 0U || key_length_bytes > LFS_KV_MAX_KEY_LENGTH_BYTES) {
        return false;
    }
    const size_t directory_bytes = strlen(directory);
    char *name = path + directory_bytes;
    memcpy(path, directory, directory_bytes + 1U);
    name[0] = prefix;
    for (size_t index = 0U; index < key_length_bytes; ++index) {
        name[1U + (index * 2U)] = hex[key[index] >> 4U];
        name[2U + (index * 2U)] = hex[key[index] & UINT8_C(0x0F)];
    }
    name[1U + (key_length_bytes * 2U)] = '\0';
    return true;
}

/* Writes the path of the key's file: in the root, or in `values` in the cross-pair put mode. */
static bool lfs_kv_make_key_path(const struct lfs_kv *adapter, const uint8_t *key,
                                 size_t key_length_bytes, char path[LFS_KV_PATH_BYTES])
{
    const char *directory = adapter->put_mode == LFS_KV_PUT_CROSS_PAIR ? LFS_KV_VALUES_PREFIX : "";
    return lfs_kv_make_path(key, key_length_bytes, directory, 'k', path);
}

/* Writes the value into the key's file, truncating it first, with no staging file and no rename. A
 * power cut between the truncation and the write leaves the key with a shorter or empty value. */
static enum kv_status lfs_kv_put_in_place(struct lfs_kv *adapter, const char *key_path,
                                          const uint8_t *value, size_t value_length_bytes)
{
    lfs_file_t file;
    int error = lfs_file_open(&adapter->filesystem, &file, key_path,
                              LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
    if (error < 0) {
        return lfs_kv_map_error(error);
    }
    const lfs_ssize_t written =
        lfs_file_write(&adapter->filesystem, &file, value, (lfs_size_t)value_length_bytes);
    if (written < 0 || (size_t)written != value_length_bytes) {
        return lfs_kv_close_after_failure(
            adapter, &file, written < 0 ? lfs_kv_map_error((int)written) : KV_STATUS_IO_ERROR);
    }
    return lfs_kv_map_error(lfs_file_close(&adapter->filesystem, &file));
}

static enum kv_status lfs_kv_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                 const uint8_t *value, size_t value_length_bytes)
{
    struct lfs_kv *adapter = context;
    char key_path[LFS_KV_PATH_BYTES];
    char staging_path[LFS_KV_PATH_BYTES];
    if (adapter == NULL || !adapter->mounted || value_length_bytes > LFS_KV_MAX_VALUE_BYTES ||
        value_length_bytes == 0U || value == NULL ||
        !lfs_kv_make_key_path(adapter, key, key_length_bytes, key_path) ||
        !lfs_kv_make_path(key, key_length_bytes, "", 't', staging_path)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }

    switch (adapter->put_mode) {
    case LFS_KV_PUT_IN_PLACE:
        return lfs_kv_put_in_place(adapter, key_path, value, value_length_bytes);
    case LFS_KV_PUT_STAGED:
    case LFS_KV_PUT_CROSS_PAIR:
        break;
    }
    lfs_file_t file;
    int error = lfs_file_open(&adapter->filesystem, &file, staging_path,
                              LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
    if (error < 0) {
        return lfs_kv_map_error(error);
    }
    const lfs_ssize_t written =
        lfs_file_write(&adapter->filesystem, &file, value, (lfs_size_t)value_length_bytes);
    if (written < 0 || (size_t)written != value_length_bytes) {
        return lfs_kv_close_after_failure(
            adapter, &file, written < 0 ? lfs_kv_map_error((int)written) : KV_STATUS_IO_ERROR);
    }
    error = lfs_file_close(&adapter->filesystem, &file);
    if (error < 0) {
        return lfs_kv_map_error(error);
    }
    return lfs_kv_map_error(lfs_rename(&adapter->filesystem, staging_path, key_path));
}

static enum kv_status lfs_kv_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                 uint8_t *value, size_t value_capacity_bytes,
                                 size_t *value_length_out)
{
    struct lfs_kv *adapter = context;
    char path[LFS_KV_PATH_BYTES];
    if (adapter == NULL || !adapter->mounted || value_length_out == NULL ||
        (value_capacity_bytes > 0U && value == NULL) ||
        !lfs_kv_make_key_path(adapter, key, key_length_bytes, path)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    lfs_file_t file;
    int error = lfs_file_open(&adapter->filesystem, &file, path, LFS_O_RDONLY);
    if (error < 0) {
        return lfs_kv_map_error(error);
    }
    const lfs_soff_t file_size = lfs_file_size(&adapter->filesystem, &file);
    if (file_size < 0) {
        return lfs_kv_close_after_failure(adapter, &file, lfs_kv_map_error((int)file_size));
    }
    if ((size_t)file_size > value_capacity_bytes) {
        return lfs_kv_close_after_failure(adapter, &file, KV_STATUS_BUFFER_TOO_SMALL);
    }
    if ((size_t)file_size > LFS_KV_MAX_VALUE_BYTES) {
        return lfs_kv_close_after_failure(adapter, &file, KV_STATUS_IO_ERROR);
    }
    const lfs_ssize_t read =
        lfs_file_read(&adapter->filesystem, &file, adapter->staged_value, (lfs_size_t)file_size);
    error = lfs_file_close(&adapter->filesystem, &file);
    if (read < 0) {
        return lfs_kv_map_error((int)read);
    }
    if (read != file_size) {
        return KV_STATUS_IO_ERROR;
    }
    if (error < 0) {
        return lfs_kv_map_error(error);
    }
    if (file_size > 0) {
        memcpy(value, adapter->staged_value, (size_t)file_size);
    }
    *value_length_out = (size_t)file_size;
    return KV_STATUS_OK;
}

static enum kv_status lfs_kv_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    struct lfs_kv *adapter = context;
    char path[LFS_KV_PATH_BYTES];
    if (adapter == NULL || !adapter->mounted ||
        !lfs_kv_make_key_path(adapter, key, key_length_bytes, path)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return lfs_kv_map_error(lfs_remove(&adapter->filesystem, path));
}

static enum kv_status lfs_kv_sync(void *context)
{
    const struct lfs_kv *adapter = context;
    return adapter != NULL && adapter->mounted ? KV_STATUS_OK : KV_STATUS_INVALID_ARGUMENT;
}

static enum kv_status lfs_kv_reopen(void *context)
{
    struct lfs_kv *adapter = context;
    if (adapter == NULL || !adapter->mounted) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (lfs_unmount(&adapter->filesystem) < 0) {
        return KV_STATUS_IO_ERROR;
    }
    adapter->mounted = false;
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->device, &interrupted) != FSIM_STATUS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    if (interrupted && fsim_device_reopen(adapter->device) != FSIM_STATUS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    if (lfs_mount(&adapter->filesystem, &adapter->config) < 0) {
        return KV_STATUS_IO_ERROR;
    }
    adapter->mounted = true;
    return KV_STATUS_OK;
}

/* lfs_fs_gc restores consistency, compacts the metadata pairs that pass the library's threshold
 * and fills the allocator's lookahead; it changes no key or value. */
static enum kv_status lfs_kv_collect(void *context)
{
    struct lfs_kv *adapter = context;
    if (adapter == NULL || !adapter->mounted) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return lfs_kv_map_error(lfs_fs_gc(&adapter->filesystem));
}

static const struct kv_maintenance lfs_kv_maintenance = {.collect = lfs_kv_collect};

struct kv_store lfs_kv_as_store(struct lfs_kv *adapter)
{
    const struct kv_store store = {.context = adapter,
                                   .put = lfs_kv_put,
                                   .get = lfs_kv_get,
                                   .remove = lfs_kv_remove,
                                   .sync = lfs_kv_sync,
                                   .reopen = lfs_kv_reopen,
                                   .maintenance = &lfs_kv_maintenance};
    return store;
}
