#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <spiffs.h>
#include <spiffs_kv/spiffs_kv.h>
#include <spiffs_nucleus.h>

enum {
    SPIFFS_KV_PAGE_SIZE_BYTES = 256,
    SPIFFS_KV_OPEN_FILE_LIMIT = 4,
    SPIFFS_KV_PATH_CAPACITY = (1 + (2 * SPIFFS_KV_MAX_KEY_BYTES) + 1)
};

struct spiffs_kv {
    struct fsim_device *device;
    spiffs_config config;
    spiffs filesystem;
    u8_t work[2 * SPIFFS_KV_PAGE_SIZE_BYTES];
    u8_t fd_space[SPIFFS_KV_OPEN_FILE_LIMIT * sizeof(spiffs_fd)];
    bool mounted;
};

/* The library passes the file system it operates on to every flash callback. The adapter is stored
 * as that file system's user data, so each callback reaches the flash of its own adapter only. */
static struct spiffs_kv *spiffs_kv_from_file_system(const spiffs *file_system)
{
    return file_system == NULL ? NULL : file_system->user_data;
}

static s32_t spiffs_kv_hal_read(spiffs *file_system, u32_t address, u32_t size, u8_t *destination)
{
    const struct spiffs_kv *adapter = spiffs_kv_from_file_system(file_system);
    if (adapter == NULL) {
        return SPIFFS_ERR_INTERNAL;
    }
    return fsim_read(adapter->device, address, destination, size) == FSIM_STATUS_OK
               ? SPIFFS_OK
               : SPIFFS_ERR_INTERNAL;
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

/* Erases every sector covered by the range. The library always passes whole sectors. */
static s32_t spiffs_kv_hal_erase(spiffs *file_system, u32_t address, u32_t size)
{
    const struct spiffs_kv *adapter = spiffs_kv_from_file_system(file_system);
    if (adapter == NULL || address % SPIFFS_KV_SECTOR_SIZE_BYTES != 0U ||
        size % SPIFFS_KV_SECTOR_SIZE_BYTES != 0U) {
        return SPIFFS_ERR_INTERNAL;
    }
    for (u32_t sector = address / SPIFFS_KV_SECTOR_SIZE_BYTES;
         sector < (address + size) / SPIFFS_KV_SECTOR_SIZE_BYTES; ++sector) {
        if (fsim_erase_sector(adapter->device, sector) != FSIM_STATUS_OK) {
            return SPIFFS_ERR_INTERNAL;
        }
    }
    return SPIFFS_OK;
}

static bool spiffs_kv_layout_matches(const struct fsim_geometry *geometry)
{
    return geometry->sector_size_bytes == SPIFFS_KV_SECTOR_SIZE_BYTES &&
           geometry->sector_count == SPIFFS_KV_SECTOR_COUNT &&
           geometry->program_unit_bytes == SPIFFS_KV_PROGRAM_UNIT_BYTES;
}

static void spiffs_kv_configure(struct spiffs_kv *adapter)
{
    adapter->config = (spiffs_config){
        .hal_read_f = spiffs_kv_hal_read,
        .hal_write_f = spiffs_kv_hal_write,
        .hal_erase_f = spiffs_kv_hal_erase,
        .phys_size = SPIFFS_KV_SECTOR_SIZE_BYTES * SPIFFS_KV_SECTOR_COUNT,
        .phys_addr = 0U,
        .phys_erase_block = SPIFFS_KV_SECTOR_SIZE_BYTES,
        .log_block_size = SPIFFS_KV_SECTOR_SIZE_BYTES,
        .log_page_size = SPIFFS_KV_PAGE_SIZE_BYTES,
    };
}

enum spiffs_kv_status spiffs_kv_create(struct fsim_device *device, struct spiffs_kv **adapter_out)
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
    if (!spiffs_kv_layout_matches(&geometry)) {
        return SPIFFS_KV_STATUS_INVALID_ARGUMENT;
    }
    struct spiffs_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return SPIFFS_KV_STATUS_NO_MEMORY;
    }
    adapter->device = device;
    spiffs_kv_configure(adapter);
    adapter->filesystem.user_data = adapter;
    *adapter_out = adapter;
    return SPIFFS_KV_STATUS_OK;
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
    return spiffs_kv_mount_image(adapter);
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

/* Writes "/" followed by the key bytes as lowercase hexadecimal. Returns false for empty or
 * oversized keys. */
static bool spiffs_kv_encode_path(const uint8_t *key, size_t key_length_bytes,
                                  char path[SPIFFS_KV_PATH_CAPACITY])
{
    static const char digits[] = "0123456789abcdef";
    if (key == NULL || key_length_bytes == 0U || key_length_bytes > SPIFFS_KV_MAX_KEY_BYTES) {
        return false;
    }
    path[0] = '/';
    for (size_t index = 0U; index < key_length_bytes; ++index) {
        path[1U + (2U * index)] = digits[(size_t)(key[index] >> 4U)];
        path[1U + (2U * index) + 1U] = digits[(size_t)(key[index] & 0x0FU)];
    }
    path[1U + (2U * key_length_bytes)] = '\0';
    return true;
}

static enum kv_status spiffs_kv_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                    const uint8_t *value, size_t value_length_bytes)
{
    struct spiffs_kv *adapter = context;
    char path[SPIFFS_KV_PATH_CAPACITY];
    if (!spiffs_kv_encode_path(key, key_length_bytes, path) || !adapter->mounted ||
        value_length_bytes == 0U || value == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const spiffs_file file =
        SPIFFS_open(&adapter->filesystem, path, SPIFFS_CREAT | SPIFFS_TRUNC | SPIFFS_WRONLY, 0U);
    if (file < 0) {
        return KV_STATUS_IO_ERROR;
    }
    const s32_t written =
        SPIFFS_write(&adapter->filesystem, file, (void *)value, (s32_t)value_length_bytes);
    const s32_t closed = SPIFFS_close(&adapter->filesystem, file);
    if (written < 0 || (size_t)written != value_length_bytes || closed != SPIFFS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    return KV_STATUS_OK;
}

static enum kv_status spiffs_kv_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                    uint8_t *value, size_t value_capacity_bytes,
                                    size_t *value_length_out)
{
    struct spiffs_kv *adapter = context;
    char path[SPIFFS_KV_PATH_CAPACITY];
    if (!spiffs_kv_encode_path(key, key_length_bytes, path) || !adapter->mounted ||
        value_length_out == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    spiffs_stat status;
    const s32_t stat_status = SPIFFS_stat(&adapter->filesystem, path, &status);
    if (stat_status == SPIFFS_ERR_NOT_FOUND) {
        return KV_STATUS_NOT_FOUND;
    }
    if (stat_status != SPIFFS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    if (status.size > value_capacity_bytes) {
        return KV_STATUS_BUFFER_TOO_SMALL;
    }
    const spiffs_file file = SPIFFS_open(&adapter->filesystem, path, SPIFFS_RDONLY, 0U);
    if (file < 0) {
        return KV_STATUS_IO_ERROR;
    }
    const s32_t read = SPIFFS_read(&adapter->filesystem, file, value, (s32_t)status.size);
    const s32_t closed = SPIFFS_close(&adapter->filesystem, file);
    if (read < 0 || (u32_t)read != status.size || closed != SPIFFS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    *value_length_out = (size_t)status.size;
    return KV_STATUS_OK;
}

static enum kv_status spiffs_kv_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    struct spiffs_kv *adapter = context;
    char path[SPIFFS_KV_PATH_CAPACITY];
    if (!spiffs_kv_encode_path(key, key_length_bytes, path) || !adapter->mounted) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const s32_t removed = SPIFFS_remove(&adapter->filesystem, path);
    if (removed == SPIFFS_ERR_NOT_FOUND) {
        return KV_STATUS_NOT_FOUND;
    }
    return removed == SPIFFS_OK ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

/* Each file is closed after its write and the library writes through, so there is nothing to flush.
 */
static enum kv_status spiffs_kv_sync(void *context)
{
    const struct spiffs_kv *adapter = context;
    return adapter->mounted ? KV_STATUS_OK : KV_STATUS_INVALID_ARGUMENT;
}

static enum kv_status spiffs_kv_reopen(void *context)
{
    struct spiffs_kv *adapter = context;
    if (!adapter->mounted) {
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
    return spiffs_kv_mount_image(adapter) == SPIFFS_KV_STATUS_OK ? KV_STATUS_OK
                                                                 : KV_STATUS_IO_ERROR;
}

struct kv_store spiffs_kv_as_store(struct spiffs_kv *adapter)
{
    const struct kv_store store = {.context = adapter,
                                   .put = spiffs_kv_put,
                                   .get = spiffs_kv_get,
                                   .remove = spiffs_kv_remove,
                                   .sync = spiffs_kv_sync,
                                   .reopen = spiffs_kv_reopen};
    return store;
}
