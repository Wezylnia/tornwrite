#include <stdbool.h>

#include <flashkv/config.h>
#include <flashkv_kv/flashkv_kv.h>
#include <flashkv_kv/scan_target.h>

/* The geometries of the target: the comparison geometry, with a program unit of one byte or of four
 * bytes (the word of the nRF52840 flash), and the 7 sectors of 131,072 bytes of the STM32F407
 * board, with one-byte units. The engine programs any unit that divides its sector size, and
 * refuses the 4 sectors of 16,384 bytes at format, since its 2 anchor sectors leave too few data
 * sectors for its chain limit. */
#define FLASHKV_SCAN_SECTOR_SIZE_BYTES       4096U
#define FLASHKV_SCAN_SECTOR_COUNT            16U
#define FLASHKV_SCAN_LARGE_SECTOR_SIZE_BYTES 131072U
#define FLASHKV_SCAN_LARGE_SECTOR_COUNT      7U
#define FLASHKV_SCAN_READ_UNIT_BYTES         1U
#define FLASHKV_SCAN_PROGRAM_UNIT_BYTES      1U
#define FLASHKV_SCAN_WORD_PROGRAM_UNIT_BYTES 4U

static bool flashkv_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    const bool comparison_layout = geometry->sector_size_bytes == FLASHKV_SCAN_SECTOR_SIZE_BYTES &&
                                   geometry->sector_count == FLASHKV_SCAN_SECTOR_COUNT;
    const bool large_layout = geometry->sector_size_bytes == FLASHKV_SCAN_LARGE_SECTOR_SIZE_BYTES &&
                              geometry->sector_count == FLASHKV_SCAN_LARGE_SECTOR_COUNT;
    const bool one_byte_unit = geometry->program_unit_bytes == FLASHKV_SCAN_PROGRAM_UNIT_BYTES;
    const bool word_unit =
        comparison_layout && geometry->program_unit_bytes == FLASHKV_SCAN_WORD_PROGRAM_UNIT_BYTES;
    return (comparison_layout || large_layout) &&
           geometry->read_unit_bytes == FLASHKV_SCAN_READ_UNIT_BYTES &&
           (one_byte_unit || word_unit);
}

static enum scan_status flashkv_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct flashkv_kv *adapter = NULL;
    if (flashkv_kv_create(device, &adapter) != FLASHKV_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void flashkv_scan_destroy(void *adapter)
{
    flashkv_kv_destroy(adapter);
}

static enum scan_status flashkv_scan_format_and_mount(void *adapter)
{
    return flashkv_kv_format(adapter) == FLASHKV_KV_STATUS_OK ? SCAN_STATUS_OK
                                                              : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status flashkv_scan_mount(void *adapter)
{
    return flashkv_kv_mount(adapter) == FLASHKV_KV_STATUS_OK ? SCAN_STATUS_OK
                                                             : SCAN_STATUS_DEVICE_ERROR;
}

static struct kv_store flashkv_scan_as_store(void *adapter)
{
    return flashkv_kv_as_store(adapter);
}

static const struct scan_target flashkv_scan_target_value = {
    .name = "flashkv",
    .supports_geometry = flashkv_scan_supports_geometry,
    .create = flashkv_scan_create,
    .destroy = flashkv_scan_destroy,
    .format_and_mount = flashkv_scan_format_and_mount,
    .mount = flashkv_scan_mount,
    .as_store = flashkv_scan_as_store,
    .key_limit = FKV_MAX_KEYS,
};

const struct scan_target *flashkv_scan_target(void)
{
    return &flashkv_scan_target_value;
}
