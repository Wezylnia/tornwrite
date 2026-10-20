#ifndef FLASHKV_FLASH_PORT_H
#define FLASHKV_FLASH_PORT_H

#include <stddef.h>
#include <stdint.h>

/* The engine's only access to flash. A port is supplied by the caller. A power cut is not reported
 * separately: it appears as FKV_PORT_ERROR from the operation it interrupted. */

enum fkv_port_status { FKV_PORT_OK = 0, FKV_PORT_ERROR = -1 };

struct fkv_flash_port {
    void *context;
    size_t sector_size_bytes;
    size_t sector_count;
    size_t program_unit_bytes;
    enum fkv_port_status (*read)(void *context, size_t address_bytes, uint8_t *buffer,
                                 size_t length_bytes);
    enum fkv_port_status (*program)(void *context, size_t address_bytes, const uint8_t *buffer,
                                    size_t length_bytes);
    enum fkv_port_status (*erase)(void *context, size_t sector_index);
};

#endif
