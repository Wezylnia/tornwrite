#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <levelx_kv/levelx_kv.h>
#include <levelx_kv/scan_target.h>

/* The flash layouts of the target: 16 sectors of 4096 bytes programmed one byte or four bytes at a
 * time, the 4 sectors of 16,384 bytes and the 7 sectors of 131,072 bytes of the STM32F407 boards.
 * Every layout reads single bytes. The 8 sectors of 256 bytes are not a layout: LevelX needs a
 * block of at least three 512-byte logical sectors. The target's store keeps the low 29 bits of a
 * campaign key as the number of the logical sector. Campaign keys that differ only in the top
 * three bits of the last byte name the same sector, and a key whose low 29 bits are all ones names
 * the sector number that LevelX reserves, so the store refuses it. */
struct levelx_scan_layout {
    size_t sector_size_bytes;
    size_t sector_count;
    size_t program_unit_bytes;
};

static const struct levelx_scan_layout levelx_scan_layouts[] = {
    {4096U, 16U, 1U},
    {4096U, 16U, 4U},
    {16384U, 4U, 1U},
    {131072U, 7U, 1U},
};
#define LEVELX_SCAN_READ_UNIT_BYTES 1U

static bool levelx_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    const size_t layout_count = sizeof(levelx_scan_layouts) / sizeof(levelx_scan_layouts[0]);
    for (size_t index = 0U; index < layout_count; ++index) {
        const struct levelx_scan_layout *layout = &levelx_scan_layouts[index];
        if (geometry->sector_size_bytes == layout->sector_size_bytes &&
            geometry->sector_count == layout->sector_count &&
            geometry->program_unit_bytes == layout->program_unit_bytes &&
            geometry->read_unit_bytes == LEVELX_SCAN_READ_UNIT_BYTES) {
            return true;
        }
    }
    return false;
}

static enum scan_status levelx_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct levelx_kv *adapter = NULL;
    if (levelx_kv_create(device, &adapter) != LEVELX_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void levelx_scan_destroy(void *adapter)
{
    levelx_kv_destroy(adapter);
}

static enum scan_status levelx_scan_format_and_mount(void *adapter)
{
    return levelx_kv_format(adapter) == LEVELX_KV_STATUS_OK ? SCAN_STATUS_OK
                                                            : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status levelx_scan_mount(void *adapter)
{
    return levelx_kv_mount(adapter) == LEVELX_KV_STATUS_OK ? SCAN_STATUS_OK
                                                           : SCAN_STATUS_DEVICE_ERROR;
}

/* The key bits that LevelX keeps in a logical sector number: the low 29 bits of the four-byte key.
 */
#define LEVELX_SCAN_KEY_TOP_BYTE_MASK  0x1FU
#define LEVELX_SCAN_KEY_TOP_BYTE_INDEX 3U

/* Writes into `adapter_key` the key that LevelX sees for `key`: the four bytes with the top three
 * bits of the last byte cleared. Returns false for a NULL key or a key that is not four bytes
 * long. */
static bool levelx_scan_adapter_key(const uint8_t *key, size_t key_length_bytes,
                                    uint8_t adapter_key[LEVELX_KV_KEY_BYTES])
{
    if (key == NULL || key_length_bytes != LEVELX_KV_KEY_BYTES) {
        return false;
    }
    for (size_t index = 0U; index < LEVELX_KV_KEY_BYTES; ++index) {
        adapter_key[index] = key[index];
    }
    adapter_key[LEVELX_SCAN_KEY_TOP_BYTE_INDEX] &= LEVELX_SCAN_KEY_TOP_BYTE_MASK;
    return true;
}

static enum kv_status levelx_scan_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                      const uint8_t *value, size_t value_length_bytes)
{
    uint8_t adapter_key[LEVELX_KV_KEY_BYTES];
    if (!levelx_scan_adapter_key(key, key_length_bytes, adapter_key)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct kv_store store = levelx_kv_as_store(context);
    return store.put(store.context, adapter_key, sizeof(adapter_key), value, value_length_bytes);
}

static enum kv_status levelx_scan_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                      uint8_t *value, size_t value_capacity_bytes,
                                      size_t *value_length_out)
{
    uint8_t adapter_key[LEVELX_KV_KEY_BYTES];
    if (!levelx_scan_adapter_key(key, key_length_bytes, adapter_key)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct kv_store store = levelx_kv_as_store(context);
    return store.get(store.context, adapter_key, sizeof(adapter_key), value, value_capacity_bytes,
                     value_length_out);
}

static enum kv_status levelx_scan_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    uint8_t adapter_key[LEVELX_KV_KEY_BYTES];
    if (!levelx_scan_adapter_key(key, key_length_bytes, adapter_key)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct kv_store store = levelx_kv_as_store(context);
    return store.remove(store.context, adapter_key, sizeof(adapter_key));
}

/* The store of the target has the adapter as its context. Its callbacks map each key to the
 * logical sector form before the adapter sees it; sync, reopen and the maintenance table are the
 * adapter's. */
static struct kv_store levelx_scan_as_store(void *adapter)
{
    struct kv_store store = levelx_kv_as_store(adapter);
    store.put = levelx_scan_put;
    store.get = levelx_scan_get;
    store.remove = levelx_scan_remove;
    return store;
}

static const struct scan_target levelx_scan_target_value = {
    .name = "levelx",
    .supports_geometry = levelx_scan_supports_geometry,
    .create = levelx_scan_create,
    .destroy = levelx_scan_destroy,
    .format_and_mount = levelx_scan_format_and_mount,
    .mount = levelx_scan_mount,
    .as_store = levelx_scan_as_store,
};

const struct scan_target *levelx_scan_target(void)
{
    return &levelx_scan_target_value;
}
