#include "format.h"

#include <stddef.h>
#include <string.h>

#include "codec.h"
#include "crc32c.h"

/* ASCII "FKV1" at the start of every valid sector header. */
static const uint8_t sector_magic[4] = {0x46U, 0x4BU, 0x56U, 0x31U};

enum {
    FKV_SECTOR_MAGIC_OFFSET = 0,
    FKV_SECTOR_VERSION_OFFSET = 4,
    FKV_SECTOR_FLAGS_OFFSET = 5,
    FKV_SECTOR_PADDING_OFFSET = 6,
    FKV_SECTOR_PADDING_BYTES = 2,
    FKV_SECTOR_SEQUENCE_OFFSET = 8,
    FKV_SECTOR_CRC_OFFSET = 12
};

/* The CRC covers every header byte before the CRC field. */
static uint32_t sector_header_crc(const uint8_t *bytes)
{
    return fkv_crc32c_finish(fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, FKV_SECTOR_CRC_OFFSET));
}

static bool sector_header_is_erased(const uint8_t *bytes)
{
    for (size_t index = 0U; index < FKV_SECTOR_HEADER_BYTES; ++index) {
        if (bytes[index] != 0xFFU) {
            return false;
        }
    }
    return true;
}

static bool sector_header_is_valid(const uint8_t *bytes)
{
    return memcmp(bytes + FKV_SECTOR_MAGIC_OFFSET, sector_magic, sizeof(sector_magic)) == 0 &&
           bytes[FKV_SECTOR_VERSION_OFFSET] == FKV_FORMAT_VERSION &&
           (bytes[FKV_SECTOR_FLAGS_OFFSET] & ~FKV_SECTOR_FLAG_SNAPSHOT) == 0U &&
           bytes[FKV_SECTOR_PADDING_OFFSET] == 0U && bytes[FKV_SECTOR_PADDING_OFFSET + 1] == 0U &&
           fkv_load_u32(bytes + FKV_SECTOR_CRC_OFFSET) == sector_header_crc(bytes);
}

void fkv_sector_header_encode(const struct fkv_sector_header *header, uint8_t *bytes)
{
    memcpy(bytes + FKV_SECTOR_MAGIC_OFFSET, sector_magic, sizeof(sector_magic));
    bytes[FKV_SECTOR_VERSION_OFFSET] = FKV_FORMAT_VERSION;
    bytes[FKV_SECTOR_FLAGS_OFFSET] = (uint8_t)(header->snapshot ? FKV_SECTOR_FLAG_SNAPSHOT : 0U);
    memset(bytes + FKV_SECTOR_PADDING_OFFSET, 0, FKV_SECTOR_PADDING_BYTES);
    fkv_store_u32(bytes + FKV_SECTOR_SEQUENCE_OFFSET, header->sequence);
    fkv_store_u32(bytes + FKV_SECTOR_CRC_OFFSET, sector_header_crc(bytes));
}

enum fkv_sector_class fkv_sector_header_parse(const uint8_t *bytes,
                                              struct fkv_sector_header *header_out)
{
    if (sector_header_is_erased(bytes)) {
        return FKV_SECTOR_ERASED;
    }
    if (!sector_header_is_valid(bytes)) {
        return FKV_SECTOR_GARBAGE;
    }
    header_out->sequence = fkv_load_u32(bytes + FKV_SECTOR_SEQUENCE_OFFSET);
    header_out->snapshot = (bytes[FKV_SECTOR_FLAGS_OFFSET] & FKV_SECTOR_FLAG_SNAPSHOT) != 0U;
    return FKV_SECTOR_VALID;
}
