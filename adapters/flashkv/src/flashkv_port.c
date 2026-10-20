#include <flashkv_kv/flashkv_port.h>

/* Each callback forwards to the device. The device rejects out-of-range and interrupted operations
 * with a status other than OK, which the port reports as an error. */

static enum fkv_port_status flashkv_port_read(void *context, size_t address_bytes, uint8_t *buffer,
                                              size_t length_bytes)
{
    return fsim_read(context, address_bytes, buffer, length_bytes) == FSIM_STATUS_OK
               ? FKV_PORT_OK
               : FKV_PORT_ERROR;
}

static enum fkv_port_status flashkv_port_program(void *context, size_t address_bytes,
                                                 const uint8_t *buffer, size_t length_bytes)
{
    return fsim_program(context, address_bytes, buffer, length_bytes) == FSIM_STATUS_OK
               ? FKV_PORT_OK
               : FKV_PORT_ERROR;
}

static enum fkv_port_status flashkv_port_erase(void *context, size_t sector_index)
{
    return fsim_erase_sector(context, sector_index) == FSIM_STATUS_OK ? FKV_PORT_OK
                                                                      : FKV_PORT_ERROR;
}

bool flashkv_port_from_device(struct fsim_device *device, struct fkv_flash_port *port_out)
{
    if (device == NULL || port_out == NULL) {
        return false;
    }
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    if (fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK) {
        return false;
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
    return true;
}
