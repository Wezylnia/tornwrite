#include "file_flash.h"

#include <stddef.h>
#include <stdint.h>

#include <flashkv/flash_port.h>

/* The semihosting operations that the file flash uses. Each takes a block of words, whose address
 * is passed in r1, and returns its result in r0. */
#define SEMIHOSTING_OPEN  0x01U
#define SEMIHOSTING_WRITE 0x05U
#define SEMIHOSTING_READ  0x06U
#define SEMIHOSTING_SEEK  0x0AU

/* The open modes of the semihosting interface: "r+b" opens an existing binary file for reading and
 * writing, and "w+b" creates or truncates a binary file. */
#define OPEN_MODE_READ_WRITE_EXISTING 3U
#define OPEN_MODE_WRITE_CREATE        7U

#define FLASH_FILE_NAME    "flash.img"
#define FLASH_SECTOR_BYTES 4096U
#define FLASH_SECTOR_COUNT 4U
#define FLASH_BYTES        (FLASH_SECTOR_BYTES * FLASH_SECTOR_COUNT)
/* An erase writes this many bytes at a time, so that a power cut can leave a sector partly erased.
 */
#define ERASE_CHUNK_BYTES 16U

static uint32_t flash_handle;
static const uint8_t erased_chunk[ERASE_CHUNK_BYTES] = {
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
};

/* Runs the semihosting operation with the given number on the block of words, in semihost_call.S,
 * and returns the result of the operation. */
int32_t semihost_call(uint32_t operation, uint32_t *block);

static int host_open(const char *name, uint32_t mode, uint32_t *handle_out)
{
    uint32_t block[3];
    int32_t handle = 0;
    size_t length = 0U;

    while (name[length] != '\0') {
        length++;
    }
    block[0] = (uint32_t)(uintptr_t)name;
    block[1] = mode;
    block[2] = (uint32_t)length;
    handle = semihost_call(SEMIHOSTING_OPEN, block);
    if (handle < 0) {
        return -1;
    }
    *handle_out = (uint32_t)handle;
    return 0;
}

static int host_seek(uint32_t handle, size_t position)
{
    uint32_t block[2];

    block[0] = handle;
    block[1] = (uint32_t)position;
    return semihost_call(SEMIHOSTING_SEEK, block) == 0 ? 0 : -1;
}

/* Writes length bytes. The operation returns the number of bytes that were not written. */
static int host_write(uint32_t handle, const uint8_t *buffer, size_t length)
{
    uint32_t block[3];

    block[0] = handle;
    block[1] = (uint32_t)(uintptr_t)buffer;
    block[2] = (uint32_t)length;
    return semihost_call(SEMIHOSTING_WRITE, block) == 0 ? 0 : -1;
}

/* Reads length bytes into buffer. The host writes the bytes, through the address that the block
 * holds, so the buffer is not const. The operation returns the number of bytes that were not read.
 */
// NOLINTNEXTLINE(readability-non-const-parameter)
static int host_read(uint32_t handle, uint8_t *buffer, size_t length)
{
    uint32_t block[3];

    block[0] = handle;
    block[1] = (uint32_t)(uintptr_t)buffer;
    block[2] = (uint32_t)length;
    return semihost_call(SEMIHOSTING_READ, block) == 0 ? 0 : -1;
}

static int address_is_inside(size_t address_bytes, size_t length_bytes)
{
    return address_bytes <= FLASH_BYTES && length_bytes <= FLASH_BYTES - address_bytes;
}

static enum fkv_port_status file_read(void *context, size_t address_bytes, uint8_t *buffer,
                                      size_t length_bytes)
{
    (void)context;
    if (!address_is_inside(address_bytes, length_bytes)) {
        return FKV_PORT_ERROR;
    }
    if (host_seek(flash_handle, address_bytes) != 0 ||
        host_read(flash_handle, buffer, length_bytes) != 0) {
        return FKV_PORT_ERROR;
    }
    return FKV_PORT_OK;
}

/* A program of a NOR part only clears bits: each byte becomes the AND of its value and the data. It
 * is written one byte at a time, so that a power cut can stop it between two bytes. */
static enum fkv_port_status file_program(void *context, size_t address_bytes, const uint8_t *buffer,
                                         size_t length_bytes)
{
    (void)context;
    if (!address_is_inside(address_bytes, length_bytes)) {
        return FKV_PORT_ERROR;
    }
    for (size_t index = 0U; index < length_bytes; index++) {
        uint8_t current = 0U;
        uint8_t programmed = 0U;

        if (file_read(NULL, address_bytes + index, &current, 1U) != FKV_PORT_OK) {
            return FKV_PORT_ERROR;
        }
        programmed = (uint8_t)(current & buffer[index]);
        if (host_seek(flash_handle, address_bytes + index) != 0 ||
            host_write(flash_handle, &programmed, 1U) != 0) {
            return FKV_PORT_ERROR;
        }
    }
    return FKV_PORT_OK;
}

static enum fkv_port_status file_erase(void *context, size_t sector_index)
{
    size_t start = 0U;

    (void)context;
    if (sector_index >= FLASH_SECTOR_COUNT) {
        return FKV_PORT_ERROR;
    }
    start = sector_index * FLASH_SECTOR_BYTES;
    for (size_t offset = 0U; offset < FLASH_SECTOR_BYTES; offset += ERASE_CHUNK_BYTES) {
        if (host_seek(flash_handle, start + offset) != 0 ||
            host_write(flash_handle, erased_chunk, ERASE_CHUNK_BYTES) != 0) {
            return FKV_PORT_ERROR;
        }
    }
    return FKV_PORT_OK;
}

int file_flash_open(void)
{
    return host_open(FLASH_FILE_NAME, OPEN_MODE_READ_WRITE_EXISTING, &flash_handle);
}

struct fkv_flash_port file_flash_port(void)
{
    const struct fkv_flash_port port = {
        .context = NULL,
        .sector_size_bytes = FLASH_SECTOR_BYTES,
        .sector_count = FLASH_SECTOR_COUNT,
        .program_unit_bytes = 1U,
        .read = file_read,
        .program = file_program,
        .erase = file_erase,
    };
    return port;
}

int host_file_create(const char *name, uint32_t *handle_out)
{
    return host_open(name, OPEN_MODE_WRITE_CREATE, handle_out);
}

int host_file_write(uint32_t handle, const uint8_t *buffer, size_t length)
{
    return host_write(handle, buffer, length);
}
