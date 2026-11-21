#include "flash_driver.h"

#include <stdbool.h>
#include <stdint.h>

/* The token that LevelX adds word offsets to. It is never dereferenced. */
#define LEVELX_FLASH_BASE_TOKEN    0x10000000U
#define LEVELX_FLASH_ERASED_BYTE   0xFFU
#define LEVELX_FLASH_BITS_PER_BYTE 8U

void levelx_flash_decode_words(const uint8_t *bytes, size_t word_count, ULONG *words)
{
    for (size_t word = 0U; word < word_count; ++word) {
        ULONG value = 0U;
        for (size_t byte = LEVELX_FLASH_WORD_BYTES; byte > 0U; --byte) {
            value = (value << LEVELX_FLASH_BITS_PER_BYTE) |
                    bytes[(word * LEVELX_FLASH_WORD_BYTES) + (byte - 1U)];
        }
        words[word] = value;
    }
}

void levelx_flash_encode_words(const ULONG *words, size_t word_count, uint8_t *bytes)
{
    for (size_t word = 0U; word < word_count; ++word) {
        for (size_t byte = 0U; byte < LEVELX_FLASH_WORD_BYTES; ++byte) {
            bytes[(word * LEVELX_FLASH_WORD_BYTES) + byte] =
                (uint8_t)(words[word] >> (byte * LEVELX_FLASH_BITS_PER_BYTE));
        }
    }
}

/* Resolves the pointer LevelX passes to the byte offset of its first word on the flash. Returns
 * false for a pointer outside the flash or a transfer larger than one logical sector. */
static bool levelx_flash_range(const LX_NOR_FLASH *nor_flash, const ULONG *flash_address,
                               ULONG words, size_t *offset_out)
{
    const struct levelx_flash_driver *driver = nor_flash->lx_nor_flash_driver_info_ptr;
    if (driver == NULL || flash_address < nor_flash->lx_nor_flash_base_address || words == 0U ||
        words > LEVELX_FLASH_SECTOR_WORDS) {
        return false;
    }
    const size_t word_offset = (size_t)(flash_address - nor_flash->lx_nor_flash_base_address);
    const size_t device_words =
        (driver->sector_size_bytes * driver->sector_count) / LEVELX_FLASH_WORD_BYTES;
    if (word_offset > device_words || words > device_words - word_offset) {
        return false;
    }
    *offset_out = word_offset * LEVELX_FLASH_WORD_BYTES;
    return true;
}

/* Sets the first `words` words of `destination` to zero. Does nothing for a NULL destination. */
static void levelx_flash_zero_fill(ULONG *destination, ULONG words)
{
    if (destination != NULL) {
        for (ULONG index = 0U; index < words; ++index) {
            destination[index] = 0U;
        }
    }
}

/* Reads through the device. A refused read or an address outside the flash leaves zeros in the
 * destination. */
static UINT levelx_flash_read(LX_NOR_FLASH *nor_flash, ULONG *flash_address, ULONG *destination,
                              ULONG words)
{
    struct levelx_flash_driver *driver = nor_flash->lx_nor_flash_driver_info_ptr;
    size_t offset = 0U;
    if (!levelx_flash_range(nor_flash, flash_address, words, &offset)) {
        levelx_flash_zero_fill(destination, words);
        return LX_ERROR;
    }
    const size_t bytes = (size_t)words * LEVELX_FLASH_WORD_BYTES;
    if (fsim_read(driver->flash, offset, driver->transfer, bytes) != FSIM_STATUS_OK) {
        levelx_flash_zero_fill(destination, words);
        return LX_ERROR;
    }
    levelx_flash_decode_words(driver->transfer, words, destination);
    return LX_SUCCESS;
}

static UINT levelx_flash_write(LX_NOR_FLASH *nor_flash, ULONG *flash_address, ULONG *source,
                               ULONG words)
{
    struct levelx_flash_driver *driver = nor_flash->lx_nor_flash_driver_info_ptr;
    size_t offset = 0U;
    if (!levelx_flash_range(nor_flash, flash_address, words, &offset)) {
        return LX_ERROR;
    }
    levelx_flash_encode_words(source, words, driver->transfer);
    const size_t bytes = (size_t)words * LEVELX_FLASH_WORD_BYTES;
    return fsim_program(driver->flash, offset, driver->transfer, bytes) == FSIM_STATUS_OK
               ? LX_SUCCESS
               : LX_ERROR;
}

static UINT levelx_flash_block_erase(LX_NOR_FLASH *nor_flash, ULONG block, ULONG erase_count)
{
    (void)erase_count;
    const struct levelx_flash_driver *driver = nor_flash->lx_nor_flash_driver_info_ptr;
    if (driver == NULL || block >= driver->sector_count) {
        return LX_ERROR;
    }
    return fsim_erase_sector(driver->flash, block) == FSIM_STATUS_OK ? LX_SUCCESS : LX_ERROR;
}

/* Reports whether every one of `count` bytes holds the erased value. */
static bool levelx_flash_bytes_are_erased(const uint8_t *bytes, size_t count)
{
    for (size_t index = 0U; index < count; ++index) {
        if (bytes[index] != LEVELX_FLASH_ERASED_BYTE) {
            return false;
        }
    }
    return true;
}

/* Reads the block one logical sector at a time and reports LX_ERROR for a byte that is not erased.
 */
static UINT levelx_flash_block_erased_verify(LX_NOR_FLASH *nor_flash, ULONG block)
{
    struct levelx_flash_driver *driver = nor_flash->lx_nor_flash_driver_info_ptr;
    if (driver == NULL || block >= driver->sector_count) {
        return LX_ERROR;
    }
    const size_t block_start = (size_t)block * driver->sector_size_bytes;
    for (size_t done = 0U; done < driver->sector_size_bytes; done += LEVELX_FLASH_SECTOR_BYTES) {
        size_t chunk = driver->sector_size_bytes - done;
        chunk = chunk < LEVELX_FLASH_SECTOR_BYTES ? chunk : LEVELX_FLASH_SECTOR_BYTES;
        if (fsim_read(driver->flash, block_start + done, driver->transfer, chunk) !=
                FSIM_STATUS_OK ||
            !levelx_flash_bytes_are_erased(driver->transfer, chunk)) {
            return LX_ERROR;
        }
    }
    return LX_SUCCESS;
}

UINT levelx_flash_driver_initialize(LX_NOR_FLASH *nor_flash)
{
    struct levelx_flash_driver *driver = nor_flash->lx_nor_flash_driver_info_ptr;
    if (driver == NULL) {
        return LX_ERROR;
    }
    /* The token is only added to and subtracted from; LevelX never dereferences it. */
    // NOLINTNEXTLINE(performance-no-int-to-ptr)
    nor_flash->lx_nor_flash_base_address = (ULONG *)(uintptr_t)LEVELX_FLASH_BASE_TOKEN;
    nor_flash->lx_nor_flash_total_blocks = (ULONG)driver->sector_count;
    nor_flash->lx_nor_flash_words_per_block =
        (ULONG)(driver->sector_size_bytes / LEVELX_FLASH_WORD_BYTES);
    nor_flash->lx_nor_flash_driver_read = levelx_flash_read;
    nor_flash->lx_nor_flash_driver_write = levelx_flash_write;
    nor_flash->lx_nor_flash_driver_block_erase = levelx_flash_block_erase;
    nor_flash->lx_nor_flash_driver_block_erased_verify = levelx_flash_block_erased_verify;
    nor_flash->lx_nor_flash_sector_buffer = driver->library_sector_words;
    return LX_SUCCESS;
}
