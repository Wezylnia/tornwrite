#include "flashkv_zephyr/flash_area_port.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>

static enum fkv_port_status area_read(void *context, size_t address_bytes, uint8_t *buffer,
                                      size_t length_bytes)
{
    const struct flashkv_zephyr_port *state = context;

    return flash_area_read(state->area, (off_t)address_bytes, buffer, length_bytes) == 0
               ? FKV_PORT_OK
               : FKV_PORT_ERROR;
}

static enum fkv_port_status area_program(void *context, size_t address_bytes, const uint8_t *buffer,
                                         size_t length_bytes)
{
    const struct flashkv_zephyr_port *state = context;

    return flash_area_write(state->area, (off_t)address_bytes, buffer, length_bytes) == 0
               ? FKV_PORT_OK
               : FKV_PORT_ERROR;
}

/* Erases one page; the sector size is the page size of the area, which the port checked. */
static enum fkv_port_status area_erase(void *context, size_t sector_index)
{
    const struct flashkv_zephyr_port *state = context;
    const struct device *device = flash_area_get_device(state->area);
    struct flash_pages_info page;

    if (flash_get_page_info_by_offs(device, state->area->fa_off, &page) != 0 ||
        sector_index >= state->area->fa_size / page.size) {
        return FKV_PORT_ERROR;
    }
    return flash_area_erase(state->area, (off_t)(sector_index * page.size), page.size) == 0
               ? FKV_PORT_OK
               : FKV_PORT_ERROR;
}

/* Reports whether every page of area has the size of its first page, and the area ends at a page
 * boundary; page_bytes_out receives that size. */
static bool area_has_uniform_pages(const struct flash_area *area, size_t *page_bytes_out)
{
    const struct device *device = flash_area_get_device(area);
    struct flash_pages_info page;
    size_t offset = 0U;

    if (device == NULL || flash_get_page_info_by_offs(device, area->fa_off, &page) != 0 ||
        page.size == 0U || area->fa_size % page.size != 0U) {
        return false;
    }
    *page_bytes_out = page.size;
    for (offset = page.size; offset < area->fa_size; offset += *page_bytes_out) {
        if (flash_get_page_info_by_offs(device, area->fa_off + (off_t)offset, &page) != 0 ||
            page.size != *page_bytes_out) {
            return false;
        }
    }
    return true;
}

enum flashkv_zephyr_status flashkv_zephyr_port_from_area(struct flashkv_zephyr_port *state,
                                                         const struct flash_area *area,
                                                         struct fkv_flash_port *port_out)
{
    size_t page_bytes = 0U;

    if (state == NULL || area == NULL || port_out == NULL) {
        return FLASHKV_ZEPHYR_INVALID_ARGUMENT;
    }
    if (!area_has_uniform_pages(area, &page_bytes)) {
        return FLASHKV_ZEPHYR_UNSUPPORTED_GEOMETRY;
    }
    state->area = area;
    port_out->context = state;
    port_out->sector_size_bytes = page_bytes;
    port_out->sector_count = area->fa_size / page_bytes;
    port_out->program_unit_bytes = flash_get_write_block_size(flash_area_get_device(area));
    port_out->read = area_read;
    port_out->program = area_program;
    port_out->erase = area_erase;
    return FLASHKV_ZEPHYR_OK;
}
