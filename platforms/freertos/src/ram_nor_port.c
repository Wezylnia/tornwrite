#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flash_port.h>

#include "board.h"

#define RAM_NOR_SECTOR_BYTES 4096U
#define RAM_NOR_SECTOR_COUNT 5U
#define RAM_NOR_ERASED_BYTE  0xFFU

static uint8_t ram_nor_bytes[RAM_NOR_SECTOR_BYTES * RAM_NOR_SECTOR_COUNT];

static bool range_is_inside(size_t address_bytes, size_t length_bytes)
{
    return address_bytes <= sizeof(ram_nor_bytes) &&
           length_bytes <= sizeof(ram_nor_bytes) - address_bytes;
}

static enum fkv_port_status ram_nor_read(void *context, size_t address_bytes, uint8_t *buffer,
                                         size_t length_bytes)
{
    (void)context;
    if (!range_is_inside(address_bytes, length_bytes)) {
        return FKV_PORT_ERROR;
    }
    for (size_t index = 0U; index < length_bytes; ++index) {
        buffer[index] = ram_nor_bytes[address_bytes + index];
    }
    return FKV_PORT_OK;
}

/* A program of a NOR part can only clear bits: each byte becomes the AND of its value and the data.
 */
static enum fkv_port_status ram_nor_program(void *context, size_t address_bytes,
                                            const uint8_t *buffer, size_t length_bytes)
{
    (void)context;
    if (!range_is_inside(address_bytes, length_bytes)) {
        return FKV_PORT_ERROR;
    }
    for (size_t index = 0U; index < length_bytes; ++index) {
        ram_nor_bytes[address_bytes + index] &= buffer[index];
    }
    return FKV_PORT_OK;
}

static enum fkv_port_status ram_nor_erase(void *context, size_t sector_index)
{
    (void)context;
    if (sector_index >= RAM_NOR_SECTOR_COUNT) {
        return FKV_PORT_ERROR;
    }
    for (size_t index = 0U; index < RAM_NOR_SECTOR_BYTES; ++index) {
        ram_nor_bytes[(sector_index * RAM_NOR_SECTOR_BYTES) + index] = RAM_NOR_ERASED_BYTE;
    }
    return FKV_PORT_OK;
}

struct fkv_flash_port ram_nor_port(void)
{
    const struct fkv_flash_port port = {
        .context = NULL,
        .sector_size_bytes = RAM_NOR_SECTOR_BYTES,
        .sector_count = RAM_NOR_SECTOR_COUNT,
        .program_unit_bytes = 1U,
        .read = ram_nor_read,
        .program = ram_nor_program,
        .erase = ram_nor_erase,
    };
    return port;
}

void ram_nor_erase_all(void)
{
    for (size_t sector = 0U; sector < RAM_NOR_SECTOR_COUNT; ++sector) {
        (void)ram_nor_erase(NULL, sector);
    }
}
