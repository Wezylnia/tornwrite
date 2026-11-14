#ifndef LEVELX_KV_FLASH_DRIVER_H
#define LEVELX_KV_FLASH_DRIVER_H

#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <lx_api.h>

/* The LevelX flash driver over a flashsim device. LevelX addresses its flash by pointers into a
 * base address; the driver treats the base as a token and reads and writes the words at the word
 * offset from it, as little-endian bytes. */

#define LEVELX_FLASH_WORD_BYTES   4U
#define LEVELX_FLASH_SECTOR_WORDS ((size_t)LX_NOR_SECTOR_SIZE)
#define LEVELX_FLASH_SECTOR_BYTES (LEVELX_FLASH_SECTOR_WORDS * LEVELX_FLASH_WORD_BYTES)

/* The state the driver calls reach through `lx_nor_flash_driver_info_ptr`. */
struct levelx_flash_driver {
    struct fsim_device *flash;
    size_t sector_size_bytes;
    size_t sector_count;
    /* The buffer LevelX moves a sector through when it reclaims a block. */
    ULONG library_sector_words[LX_NOR_SECTOR_SIZE];
    /* The bytes of one flash transfer: at most one logical sector. */
    uint8_t transfer[LEVELX_FLASH_SECTOR_BYTES];
};

/* Decodes `word_count` little-endian words from `bytes` into `words`. */
void levelx_flash_decode_words(const uint8_t *bytes, size_t word_count, ULONG *words);

/* Encodes `word_count` words of `words` as little-endian bytes into `bytes`. */
void levelx_flash_encode_words(const ULONG *words, size_t word_count, uint8_t *bytes);

/* The driver initialization that `lx_nor_flash_open_extended` calls: sets the flash geometry, the
 * base address, the sector buffer and the driver calls of `nor_flash` from the
 * `struct levelx_flash_driver` in its driver information pointer. */
UINT levelx_flash_driver_initialize(LX_NOR_FLASH *nor_flash);

#endif
