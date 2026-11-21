#include <string.h>

#include <flashkv_kv/flashkv_port.h>

/* The engine reads any byte range, so the device must read single bytes. */
#define FLASHKV_PORT_READ_UNIT_BYTES 1U

/* Each callback forwards to the device. The device rejects out-of-range and interrupted operations
 * with a status other than OK, which the port reports as an error. The program callback splits a
 * span at the program page boundaries of the device, because the device refuses a span that crosses
 * one. */

/* Sets the first `length_bytes` bytes of `buffer` to zero. Does nothing for a NULL buffer. */
static void flashkv_port_zero_fill(uint8_t *buffer, size_t length_bytes)
{
    if (buffer != NULL) {
        memset(buffer, 0, length_bytes);
    }
}

/* Reads through the device. A refused read reports FKV_PORT_ERROR and zero-fills the buffer. */
static enum fkv_port_status flashkv_port_read(void *context, size_t address_bytes, uint8_t *buffer,
                                              size_t length_bytes)
{
    if (fsim_read(context, address_bytes, buffer, length_bytes) == FSIM_STATUS_OK) {
        return FKV_PORT_OK;
    }
    flashkv_port_zero_fill(buffer, length_bytes);
    return FKV_PORT_ERROR;
}

static enum fkv_port_status flashkv_port_program(void *context, size_t address_bytes,
                                                 const uint8_t *buffer, size_t length_bytes)
{
    const size_t page_bytes = fsim_device_get_program_page_bytes(context);
    size_t written_bytes = 0U;

    do {
        const size_t address = address_bytes + written_bytes;
        size_t span_bytes = length_bytes - written_bytes;

        if (page_bytes != 0U && span_bytes > page_bytes - address % page_bytes) {
            span_bytes = page_bytes - address % page_bytes;
        }
        if (fsim_program(context, address, buffer + written_bytes, span_bytes) != FSIM_STATUS_OK) {
            return FKV_PORT_ERROR;
        }
        written_bytes += span_bytes;
    } while (written_bytes < length_bytes);
    return FKV_PORT_OK;
}

static enum fkv_port_status flashkv_port_erase(void *context, size_t sector_index)
{
    return fsim_erase_sector(context, sector_index) == FSIM_STATUS_OK ? FKV_PORT_OK
                                                                      : FKV_PORT_ERROR;
}

enum flashkv_kv_status flashkv_port_from_device(struct fsim_device *device,
                                                struct fkv_flash_port *port_out)
{
    if (device == NULL || port_out == NULL) {
        return FLASHKV_KV_STATUS_INVALID_ARGUMENT;
    }
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    if (fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK ||
        geometry.read_unit_bytes != FLASHKV_PORT_READ_UNIT_BYTES) {
        return FLASHKV_KV_STATUS_INVALID_ARGUMENT;
    }
    *port_out = (struct fkv_flash_port){
        .context = device,
        .sector_size_bytes = geometry.sector_size_bytes,
        .sector_count = geometry.sector_count,
        .program_unit_bytes = geometry.program_unit_bytes,
        .read = flashkv_port_read,
        .program = flashkv_port_program,
        .erase = flashkv_port_erase,
    };
    return FLASHKV_KV_STATUS_OK;
}
