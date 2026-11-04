#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flash_port.h>

#include "board.h"
#include "esp_rom_sys.h"

/* Defined in console.c: resets the system, which ends the run. */
void board_system_reset(void);

/* The flash of the ESP32 board: the store is five sectors of 4096 bytes at flash address 0x100000,
 * above the image of the boot loader and the program. The ROM functions erase by sector number, and
 * they read and write through word-aligned buffers, so the port copies every transfer through a
 * word-aligned staging buffer.
 *
 * A build with POWER_CUT_AFTER_OPERATIONS defined traces each completed erase and program, and
 * halts the processor after the operation with that number. */

#define STORE_BASE_ADDRESS_BYTES 0x100000U
#define STORE_SECTOR_BYTES       4096U
#define STORE_SECTOR_COUNT       5U
#define STORE_SECTOR_BASE_NUMBER (STORE_BASE_ADDRESS_BYTES / STORE_SECTOR_BYTES)
#define STORE_PROGRAM_UNIT_BYTES 4U
#define FLASH_PAGE_BYTES         256U
#define STAGING_BYTES            256U
#define READ_CHUNK_BYTES         (STAGING_BYTES - (2U * STORE_PROGRAM_UNIT_BYTES))
#define ROM_OPERATION_DONE       0

/* The ROM functions. A program writes the bytes of the source at the flash address; a read copies
 * the flash bytes to the destination. Both return ROM_OPERATION_DONE when they complete. */
extern int esp_rom_spiflash_erase_sector(uint32_t sector_number);
extern int esp_rom_spiflash_write(uint32_t dest_address_bytes, const void *source,
                                  int32_t length_bytes);
extern int esp_rom_spiflash_read(uint32_t source_address_bytes, void *destination,
                                 int32_t length_bytes);

static uint32_t staging_words[STAGING_BYTES / sizeof(uint32_t)];

#ifdef POWER_CUT_AFTER_OPERATIONS
/* The completed erases and programs of this run. */
static uint32_t operations_completed;

static void print_hex(const uint8_t *bytes, size_t length_bytes)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        (void)esp_rom_printf("%02x", (unsigned)bytes[index]);
    }
}

/* Counts the operation that has just completed. When it is the operation of the power cut, the
 * processor halts, so that no later operation runs. */
static void finish_traced_operation(void)
{
    operations_completed += 1U;
    if (operations_completed == (uint32_t)POWER_CUT_AFTER_OPERATIONS) {
        (void)esp_rom_printf("power cut after operation %u\n", (unsigned)operations_completed);
        board_system_reset();
    }
}

static void trace_erase(uint32_t sector_number)
{
    (void)esp_rom_printf("trace operation %u erase sector %u\n",
                         (unsigned)(operations_completed + 1U), (unsigned)sector_number);
    finish_traced_operation();
}

static void trace_program(uint32_t address_bytes, const uint8_t *data, size_t length_bytes)
{
    (void)esp_rom_printf("trace operation %u program address %u length %u data ",
                         (unsigned)(operations_completed + 1U), (unsigned)address_bytes,
                         (unsigned)length_bytes);
    print_hex(data, length_bytes);
    (void)esp_rom_printf("\n");
    finish_traced_operation();
}
#endif

static size_t min_size(size_t first, size_t second)
{
    return (first < second) ? first : second;
}

static bool store_range_is_inside(size_t address_bytes, size_t length_bytes)
{
    const size_t store_bytes = (size_t)STORE_SECTOR_COUNT * STORE_SECTOR_BYTES;

    return (address_bytes <= store_bytes) && (length_bytes <= store_bytes - address_bytes);
}

/* A read takes the aligned words that hold the requested bytes, and copies the requested bytes out.
 */
static enum fkv_port_status store_read(void *context, size_t address_bytes, uint8_t *buffer,
                                       size_t length_bytes)
{
    const uint8_t *staging = (const uint8_t *)staging_words;
    size_t done = 0U;

    (void)context;
    if (!store_range_is_inside(address_bytes, length_bytes)) {
        return FKV_PORT_ERROR;
    }
    while (done < length_bytes) {
        const uint32_t flash_address = (uint32_t)(STORE_BASE_ADDRESS_BYTES + address_bytes + done);
        const uint32_t aligned_address = flash_address & ~(uint32_t)(STORE_PROGRAM_UNIT_BYTES - 1U);
        const size_t lead_bytes = (size_t)(flash_address - aligned_address);
        const size_t chunk_bytes = min_size(length_bytes - done, READ_CHUNK_BYTES);
        const size_t span_bytes = (lead_bytes + chunk_bytes + STORE_PROGRAM_UNIT_BYTES - 1U) &
                                  ~(size_t)(STORE_PROGRAM_UNIT_BYTES - 1U);

        if (esp_rom_spiflash_read(aligned_address, staging_words, (int32_t)span_bytes) !=
            ROM_OPERATION_DONE) {
            return FKV_PORT_ERROR;
        }
        for (size_t index = 0U; index < chunk_bytes; ++index) {
            buffer[done + index] = staging[lead_bytes + index];
        }
        done += chunk_bytes;
    }
    return FKV_PORT_OK;
}

/* A program of a NOR part can only clear bits, and the ROM function does the same. The program is
 * split at the page boundaries, so that no ROM call crosses a page. */
static enum fkv_port_status store_program(void *context, size_t address_bytes,
                                          const uint8_t *buffer, size_t length_bytes)
{
    uint8_t *staging = (uint8_t *)staging_words;
    size_t done = 0U;

    (void)context;
    if (!store_range_is_inside(address_bytes, length_bytes) ||
        ((address_bytes % STORE_PROGRAM_UNIT_BYTES) != 0U) ||
        ((length_bytes % STORE_PROGRAM_UNIT_BYTES) != 0U)) {
        return FKV_PORT_ERROR;
    }
    while (done < length_bytes) {
        const uint32_t flash_address = (uint32_t)(STORE_BASE_ADDRESS_BYTES + address_bytes + done);
        const size_t to_page_end = FLASH_PAGE_BYTES - (flash_address % FLASH_PAGE_BYTES);
        const size_t chunk_bytes =
            min_size(length_bytes - done, min_size(to_page_end, STAGING_BYTES));

        for (size_t index = 0U; index < chunk_bytes; ++index) {
            staging[index] = buffer[done + index];
        }
        if (esp_rom_spiflash_write(flash_address, staging_words, (int32_t)chunk_bytes) !=
            ROM_OPERATION_DONE) {
            return FKV_PORT_ERROR;
        }
#ifdef POWER_CUT_AFTER_OPERATIONS
        trace_program(flash_address, staging, chunk_bytes);
#endif
        done += chunk_bytes;
    }
    return FKV_PORT_OK;
}

static enum fkv_port_status store_erase(void *context, size_t sector_index)
{
    const uint32_t sector_number = (uint32_t)(STORE_SECTOR_BASE_NUMBER + sector_index);

    (void)context;
    if (sector_index >= STORE_SECTOR_COUNT) {
        return FKV_PORT_ERROR;
    }
    if (esp_rom_spiflash_erase_sector(sector_number) != ROM_OPERATION_DONE) {
        return FKV_PORT_ERROR;
    }
#ifdef POWER_CUT_AFTER_OPERATIONS
    trace_erase(sector_number);
#endif
    return FKV_PORT_OK;
}

/* The store port of the board: five sectors of 4096 bytes, programmed in units of four bytes. */
struct fkv_flash_port board_flash_port(void)
{
    const struct fkv_flash_port port = {
        .context = NULL,
        .sector_size_bytes = STORE_SECTOR_BYTES,
        .sector_count = STORE_SECTOR_COUNT,
        .program_unit_bytes = STORE_PROGRAM_UNIT_BYTES,
        .read = store_read,
        .program = store_program,
        .erase = store_erase,
    };
    return port;
}
