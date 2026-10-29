#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr_nvs_kv/scan_target.h>
#include <zephyr_nvs_kv/zephyr_nvs_kv.h>

/* The flash layouts of the target, each read and programmed one byte at a time: 16 sectors of 4096
 * bytes, and the 4 sectors of 16,384 bytes of the STM32F407 board. The 7 sectors of 131,072 bytes
 * of the other STM32F407 board are not a layout: NVS keeps the offset inside a sector in 16 bits,
 * and nvs_mount refuses a sector above NVS_MAX_SECTOR_SIZE, 64 Kbytes (subsys/kvss/nvs/nvs.c and
 * nvs_priv.h). */
#define ZEPHYR_NVS_SCAN_SECTOR_SIZE_BYTES           4096U
#define ZEPHYR_NVS_SCAN_SECTOR_COUNT                16U
#define ZEPHYR_NVS_SCAN_STM32F407_SECTOR_SIZE_BYTES 16384U
#define ZEPHYR_NVS_SCAN_STM32F407_SECTOR_COUNT      4U
#define ZEPHYR_NVS_SCAN_PROGRAM_UNIT_BYTES          1U
/* The bytes of a key that NVS addresses: the low two bytes of the four-byte key form the id. */
#define ZEPHYR_NVS_SCAN_ID_BYTES 2U

static bool zephyr_nvs_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    const bool standard_layout = geometry->sector_size_bytes == ZEPHYR_NVS_SCAN_SECTOR_SIZE_BYTES &&
                                 geometry->sector_count == ZEPHYR_NVS_SCAN_SECTOR_COUNT;
    const bool stm32f407_layout =
        geometry->sector_size_bytes == ZEPHYR_NVS_SCAN_STM32F407_SECTOR_SIZE_BYTES &&
        geometry->sector_count == ZEPHYR_NVS_SCAN_STM32F407_SECTOR_COUNT;
    return (standard_layout || stm32f407_layout) &&
           geometry->program_unit_bytes == ZEPHYR_NVS_SCAN_PROGRAM_UNIT_BYTES;
}

/* Writes into `nvs_key` the four-byte key that NVS sees for `key`: the two low bytes of `key`, then
 * two zero bytes. Returns false for a NULL key or a key that is not four bytes long. */
static bool zephyr_nvs_scan_nvs_key(const uint8_t *key, size_t key_length_bytes,
                                    uint8_t nvs_key[ZEPHYR_NVS_KV_KEY_BYTES])
{
    if (key == NULL || key_length_bytes != ZEPHYR_NVS_KV_KEY_BYTES) {
        return false;
    }
    for (size_t index = 0U; index < ZEPHYR_NVS_KV_KEY_BYTES; ++index) {
        nvs_key[index] = index < ZEPHYR_NVS_SCAN_ID_BYTES ? key[index] : 0U;
    }
    return true;
}

static enum kv_status zephyr_nvs_scan_put(void *context, const uint8_t *key,
                                          size_t key_length_bytes, const uint8_t *value,
                                          size_t value_length_bytes)
{
    uint8_t nvs_key[ZEPHYR_NVS_KV_KEY_BYTES];
    if (!zephyr_nvs_scan_nvs_key(key, key_length_bytes, nvs_key)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct kv_store store = zephyr_nvs_kv_as_store(context);
    return store.put(store.context, nvs_key, sizeof(nvs_key), value, value_length_bytes);
}

static enum kv_status zephyr_nvs_scan_get(void *context, const uint8_t *key,
                                          size_t key_length_bytes, uint8_t *value,
                                          size_t value_capacity_bytes, size_t *value_length_out)
{
    uint8_t nvs_key[ZEPHYR_NVS_KV_KEY_BYTES];
    if (!zephyr_nvs_scan_nvs_key(key, key_length_bytes, nvs_key)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct kv_store store = zephyr_nvs_kv_as_store(context);
    return store.get(store.context, nvs_key, sizeof(nvs_key), value, value_capacity_bytes,
                     value_length_out);
}

static enum kv_status zephyr_nvs_scan_remove(void *context, const uint8_t *key,
                                             size_t key_length_bytes)
{
    uint8_t nvs_key[ZEPHYR_NVS_KV_KEY_BYTES];
    if (!zephyr_nvs_scan_nvs_key(key, key_length_bytes, nvs_key)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const struct kv_store store = zephyr_nvs_kv_as_store(context);
    return store.remove(store.context, nvs_key, sizeof(nvs_key));
}

static enum kv_status zephyr_nvs_scan_sync(void *context)
{
    const struct kv_store store = zephyr_nvs_kv_as_store(context);
    return store.sync(store.context);
}

static enum kv_status zephyr_nvs_scan_reopen(void *context)
{
    const struct kv_store store = zephyr_nvs_kv_as_store(context);
    return store.reopen(store.context);
}

static enum scan_status zephyr_nvs_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct zephyr_nvs_kv *adapter = NULL;
    if (zephyr_nvs_kv_create(device, &adapter) != ZEPHYR_NVS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void zephyr_nvs_scan_destroy(void *adapter)
{
    zephyr_nvs_kv_destroy(adapter);
}

static enum scan_status zephyr_nvs_scan_format_and_mount(void *adapter)
{
    return zephyr_nvs_kv_format(adapter) == ZEPHYR_NVS_KV_STATUS_OK ? SCAN_STATUS_OK
                                                                    : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status zephyr_nvs_scan_mount(void *adapter)
{
    return zephyr_nvs_kv_mount(adapter) == ZEPHYR_NVS_KV_STATUS_OK ? SCAN_STATUS_OK
                                                                   : SCAN_STATUS_DEVICE_ERROR;
}

/* The store of the target has the adapter as its context, and its callbacks map each key to the
 * NVS form before the adapter sees it. */
static struct kv_store zephyr_nvs_scan_as_store(void *adapter)
{
    const struct kv_store store = {.context = adapter,
                                   .put = zephyr_nvs_scan_put,
                                   .get = zephyr_nvs_scan_get,
                                   .remove = zephyr_nvs_scan_remove,
                                   .sync = zephyr_nvs_scan_sync,
                                   .reopen = zephyr_nvs_scan_reopen};
    return store;
}

static const struct scan_target zephyr_nvs_scan_target_value = {
    .name = "zephyr_nvs",
    .supports_geometry = zephyr_nvs_scan_supports_geometry,
    .create = zephyr_nvs_scan_create,
    .destroy = zephyr_nvs_scan_destroy,
    .format_and_mount = zephyr_nvs_scan_format_and_mount,
    .mount = zephyr_nvs_scan_mount,
    .as_store = zephyr_nvs_scan_as_store,
};

const struct scan_target *zephyr_nvs_scan_target(void)
{
    return &zephyr_nvs_scan_target_value;
}
