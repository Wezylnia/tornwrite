#include "settings_flash.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashsim/flashsim.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>

/* The flash area id that PARTITION_ID names, and the erased value and read unit of the device. */
#define SETTINGS_FLASH_AREA_ID         0U
#define SETTINGS_FLASH_ERASED_VALUE    0xFFU
#define SETTINGS_FLASH_READ_UNIT_BYTES 1U

/* The flash area id carries no context pointer, so the subsystem finds its device through this one
 * binding. The adapter binds itself on creation and releases the binding when it is destroyed. */
static struct device *bound_device = NULL;

bool settings_flash_device_init(struct fsim_device *flash, struct device *device_out)
{
    if (flash == NULL || device_out == NULL) {
        return false;
    }
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    if (fsim_device_get_geometry(flash, &geometry) != FSIM_STATUS_OK ||
        geometry.read_unit_bytes != SETTINGS_FLASH_READ_UNIT_BYTES) {
        return false;
    }
    device_out->flash = flash;
    device_out->sector_size_bytes = geometry.sector_size_bytes;
    device_out->sector_count = geometry.sector_count;
    device_out->parameters.write_block_size = geometry.program_unit_bytes;
    device_out->parameters.erase_value = SETTINGS_FLASH_ERASED_VALUE;
    device_out->area.fa_id = SETTINGS_FLASH_AREA_ID;
    device_out->area.fa_off = 0;
    device_out->area.fa_size = geometry.sector_size_bytes * geometry.sector_count;
    device_out->area.fa_dev = device_out;
    return true;
}

bool settings_flash_bind(struct device *device)
{
    if (device == NULL || bound_device != NULL) {
        return false;
    }
    bound_device = device;
    return true;
}

void settings_flash_unbind(const struct device *device)
{
    if (bound_device == device) {
        bound_device = NULL;
    }
}

enum settings_flash_call_status settings_flash_run_call(struct device *device,
                                                        void (*call)(void *context), void *context)
{
    jmp_buf return_point;
    device->reads_in_call = 0U;
    device->stalled = false;
    device->call_return = &return_point;
    if (setjmp(return_point) != 0) {
        device->call_return = NULL;
        return SETTINGS_FLASH_CALL_BUDGET_EXCEEDED;
    }
    call(context);
    device->call_return = NULL;
    return SETTINGS_FLASH_CALL_OK;
}

/* Reports whether `length` bytes from `offset` lie inside the area. */
static bool settings_flash_range_is_inside(const struct flash_area *area, off_t offset,
                                           size_t length)
{
    if (area == NULL || offset < 0) {
        return false;
    }
    const size_t start = (size_t)offset;
    return start <= area->fa_size && length <= area->fa_size - start;
}

int flash_area_open(uint8_t id, const struct flash_area **fa)
{
    if (fa == NULL) {
        return -EINVAL;
    }
    *fa = NULL;
    if (bound_device == NULL || id != SETTINGS_FLASH_AREA_ID) {
        return -ENODEV;
    }
    *fa = &bound_device->area;
    return 0;
}

/* The area is a view of the bound device and owns nothing, so closing it changes nothing. */
void flash_area_close(const struct flash_area *fa)
{
    (void)fa;
}

/* Sets the first `len` bytes of `dst` to zero. Does nothing for a NULL destination. */
static void settings_flash_zero_fill(void *dst, size_t len)
{
    if (dst != NULL) {
        memset(dst, 0, len);
    }
}

/* Reads through the flash of the area. A refused read or an offset outside the area leaves zeros in
 * `dst`. A read past the budget of a call sets no status: the call is abandoned before its caller
 * reads `dst`, so `dst` is left unchanged. */
int flash_area_read(const struct flash_area *fa, off_t off, void *dst, size_t len)
{
    if (!settings_flash_range_is_inside(fa, off, len) || (dst == NULL && len > 0U)) {
        settings_flash_zero_fill(dst, len);
        return -EINVAL;
    }
    const size_t address = (size_t)fa->fa_off + (size_t)off;
    struct device *device = bound_device;
    if (device != NULL && device->call_return != NULL) {
        device->reads_in_call += 1U;
        if (device->reads_in_call > SETTINGS_FLASH_READ_BUDGET_PER_CALL) {
            device->stalled = true;
            device->stalled_address_bytes = address;
            device->stalled_length_bytes = len;
            longjmp(*device->call_return, 1);
        }
    }
    if (fsim_read(fa->fa_dev->flash, address, dst, len) == FSIM_STATUS_OK) {
        return 0;
    }
    settings_flash_zero_fill(dst, len);
    return -EIO;
}

int flash_area_write(const struct flash_area *fa, off_t off, const void *src, size_t len)
{
    if (!settings_flash_range_is_inside(fa, off, len) || (src == NULL && len > 0U)) {
        return -EINVAL;
    }
    const size_t address = (size_t)fa->fa_off + (size_t)off;
    return fsim_program(fa->fa_dev->flash, address, src, len) == FSIM_STATUS_OK ? 0 : -EIO;
}

/* Erases the sectors that cover `len` bytes from `off`. Both the offset and the length must be
 * whole sectors, as FCB asks for. */
int flash_area_flatten(const struct flash_area *fa, off_t off, size_t len)
{
    if (!settings_flash_range_is_inside(fa, off, len)) {
        return -EINVAL;
    }
    const size_t sector_bytes = fa->fa_dev->sector_size_bytes;
    const size_t address = (size_t)fa->fa_off + (size_t)off;
    if (address % sector_bytes != 0U || len % sector_bytes != 0U) {
        return -EINVAL;
    }
    const size_t first_sector = address / sector_bytes;
    const size_t end_sector = first_sector + (len / sector_bytes);
    for (size_t sector = first_sector; sector < end_sector; ++sector) {
        if (fsim_erase_sector(fa->fa_dev->flash, sector) != FSIM_STATUS_OK) {
            return -EIO;
        }
    }
    return 0;
}

uint32_t flash_area_align(const struct flash_area *fa)
{
    return fa == NULL ? 0U : (uint32_t)fa->fa_dev->parameters.write_block_size;
}

const struct flash_parameters *flash_get_parameters(const struct device *dev)
{
    return dev == NULL ? NULL : &dev->parameters;
}

/* Fills `sectors` with the sectors of the bound device. Sets `count` to the number of sectors of
 * the device, and returns -ENOMEM when `count` on entry is smaller than that. */
int flash_area_get_sectors(int fa_id, uint32_t *count, struct flash_sector *sectors)
{
    if (count == NULL) {
        return -EINVAL;
    }
    if (bound_device == NULL || fa_id != (int)SETTINGS_FLASH_AREA_ID) {
        return -ENODEV;
    }
    const uint32_t available = *count;
    const uint32_t total = (uint32_t)bound_device->sector_count;
    *count = total;
    if (sectors == NULL || available < total) {
        return -ENOMEM;
    }
    for (uint32_t index = 0U; index < total; ++index) {
        sectors[index].fs_off = (off_t)((size_t)index * bound_device->sector_size_bytes);
        sectors[index].fs_size = bound_device->sector_size_bytes;
    }
    return 0;
}
