#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flash_port.h>

#include "board.h"

/* The flash of the store: sectors 6 to 10 of the STM32F407, five sectors of 128 KiB from
 * 0x08040000, above the image of the program in sectors 0 to 5. They are read through their memory
 * mapping and programmed and erased through the flash interface registers of RM0090: FLASH_KEYR,
 * FLASH_SR and FLASH_CR. */
#define STORE_BASE_ADDRESS      0x08040000U
#define STORE_SECTOR_BYTES      0x20000U
#define STORE_SECTOR_COUNT      5U
#define STORE_BYTES             (STORE_SECTOR_BYTES * STORE_SECTOR_COUNT)
#define STORE_FIRST_CHIP_SECTOR 6U

#define FLASH_KEYR       (*(volatile uint32_t *)0x40023C04U)
#define FLASH_SR         (*(volatile uint32_t *)0x40023C0CU)
#define FLASH_CR         (*(volatile uint32_t *)0x40023C10U)
#define FLASH_KEY_FIRST  0x45670123U
#define FLASH_KEY_SECOND 0xCDEF89ABU
/* FLASH_SR: the busy flag, and the error flags of an operation, write protection, programming
 * alignment, parallelism and sequence, which are cleared by writing 1 to them. */
#define FLASH_SR_BSY    (1U << 16U)
#define FLASH_SR_ERRORS ((1U << 1U) | (1U << 4U) | (1U << 5U) | (1U << 6U) | (1U << 7U))
/* FLASH_CR: programming, sector erase, the sector number field, the start of an erase and the lock.
 * PSIZE 0 programs one byte at a time; PSIZE 2 erases 32 bits at a time, at a supply of 2.7 V to
 * 3.6 V. */
#define FLASH_CR_PG        (1U << 0U)
#define FLASH_CR_SER       (1U << 1U)
#define FLASH_CR_SNB_SHIFT 3U
#define FLASH_CR_PSIZE_X32 (2U << 8U)
#define FLASH_CR_STRT      (1U << 16U)
#define FLASH_CR_LOCK      (1U << 31U)

static volatile uint8_t *store_byte(size_t address_bytes)
{
    volatile uint8_t *const store = (volatile uint8_t *)STORE_BASE_ADDRESS;

    return &store[address_bytes];
}

static bool range_is_inside(size_t address_bytes, size_t length_bytes)
{
    return address_bytes <= STORE_BYTES && length_bytes <= STORE_BYTES - address_bytes;
}

/* Waits until the flash interface is not busy. Returns whether no error flag is set; set flags are
 * cleared. */
static bool wait_until_ready(void)
{
    uint32_t errors = 0U;

    while ((FLASH_SR & FLASH_SR_BSY) != 0U) {
    }
    errors = FLASH_SR & FLASH_SR_ERRORS;
    if (errors != 0U) {
        FLASH_SR = errors;
        return false;
    }
    return true;
}

/* Unlocks FLASH_CR with the two keys when it is locked, and waits until the interface is ready.
 * Returns whether FLASH_CR is unlocked and ready. */
static bool unlock(void)
{
    if ((FLASH_CR & FLASH_CR_LOCK) != 0U) {
        FLASH_KEYR = FLASH_KEY_FIRST;
        FLASH_KEYR = FLASH_KEY_SECOND;
    }
    return (FLASH_CR & FLASH_CR_LOCK) == 0U && wait_until_ready();
}

/* Clears the operation bits of FLASH_CR and locks it. */
static void lock(void)
{
    FLASH_CR = FLASH_CR_LOCK;
}

static enum fkv_port_status flash_read(void *context, size_t address_bytes, uint8_t *buffer,
                                       size_t length_bytes)
{
    (void)context;
    if (!range_is_inside(address_bytes, length_bytes)) {
        return FKV_PORT_ERROR;
    }
    for (size_t index = 0U; index < length_bytes; ++index) {
        buffer[index] = *store_byte(address_bytes + index);
    }
    return FKV_PORT_OK;
}

/* Programs one byte. A program can only clear bits, so the byte becomes the AND of its value and
 * the data. The port writes that AND, so that Renode's model, which stores a written byte as it is,
 * holds the same byte as the chip. */
static bool program_byte(size_t address_bytes, uint8_t data)
{
    volatile uint8_t *target = store_byte(address_bytes);

    FLASH_CR = FLASH_CR_PG;
    *target = (uint8_t)(*target & data);
    return wait_until_ready();
}

static enum fkv_port_status flash_program(void *context, size_t address_bytes,
                                          const uint8_t *buffer, size_t length_bytes)
{
    bool programmed = true;

    (void)context;
    if (!range_is_inside(address_bytes, length_bytes) || !unlock()) {
        return FKV_PORT_ERROR;
    }
    for (size_t index = 0U; index < length_bytes && programmed; ++index) {
        programmed = program_byte(address_bytes + index, buffer[index]);
    }
    lock();
    return programmed ? FKV_PORT_OK : FKV_PORT_ERROR;
}

/* Erases a sector: SER and the sector number, then STRT, then the wait for the end of the erase. */
static enum fkv_port_status flash_erase(void *context, size_t sector_index)
{
    uint32_t sector_erase = 0U;
    bool erased = false;

    (void)context;
    if (sector_index >= STORE_SECTOR_COUNT || !unlock()) {
        return FKV_PORT_ERROR;
    }
    sector_erase = FLASH_CR_SER | FLASH_CR_PSIZE_X32 |
                   ((STORE_FIRST_CHIP_SECTOR + (uint32_t)sector_index) << FLASH_CR_SNB_SHIFT);
    FLASH_CR = sector_erase;
    FLASH_CR = sector_erase | FLASH_CR_STRT;
    erased = wait_until_ready();
    lock();
    return erased ? FKV_PORT_OK : FKV_PORT_ERROR;
}

/* Sectors 6 to 10 of the STM32F407 flash, through its flash interface, programmed one byte at a
 * time. */
struct fkv_flash_port board_flash_port(void)
{
    const struct fkv_flash_port port = {
        .context = NULL,
        .sector_size_bytes = STORE_SECTOR_BYTES,
        .sector_count = STORE_SECTOR_COUNT,
        .program_unit_bytes = 1U,
        .read = flash_read,
        .program = flash_program,
        .erase = flash_erase,
    };
    return port;
}
