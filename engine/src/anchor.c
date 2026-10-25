#include "anchor.h"

#include <stdbool.h>

#include "codec.h"
#include "crc32c.h"

/* Offsets of the fields inside an anchor record. */
enum { FKV_ANCHOR_SEQUENCE_OFFSET = 0, FKV_ANCHOR_SECTOR_OFFSET = 4, FKV_ANCHOR_CRC_OFFSET = 8 };

/* The checksum covers the sequence number and the sector index. */
static uint32_t anchor_checksum(const uint8_t *bytes)
{
    return fkv_crc32c_finish(fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, FKV_ANCHOR_CRC_OFFSET));
}

static bool anchor_is_erased(const uint8_t *bytes)
{
    for (size_t index = 0U; index < FKV_ANCHOR_RECORD_BYTES; ++index) {
        if (bytes[index] != FKV_ERASED_BYTE) {
            return false;
        }
    }
    return true;
}

void fkv_anchor_encode(const struct fkv_anchor *anchor, uint8_t *bytes)
{
    fkv_store_u32(&bytes[FKV_ANCHOR_SEQUENCE_OFFSET], anchor->sequence);
    fkv_store_u32(&bytes[FKV_ANCHOR_SECTOR_OFFSET], anchor->sector_index);
    fkv_store_u32(&bytes[FKV_ANCHOR_CRC_OFFSET], anchor_checksum(bytes));
}

enum fkv_slot_class fkv_anchor_parse(const uint8_t *bytes, size_t data_sector_count,
                                     struct fkv_anchor *anchor_out)
{
    uint32_t sector_index = 0U;

    if (anchor_is_erased(bytes)) {
        return FKV_SLOT_EMPTY;
    }
    if (fkv_load_u32(&bytes[FKV_ANCHOR_CRC_OFFSET]) != anchor_checksum(bytes)) {
        return FKV_SLOT_TORN;
    }
    sector_index = fkv_load_u32(&bytes[FKV_ANCHOR_SECTOR_OFFSET]);
    if ((size_t)sector_index >= data_sector_count) {
        return FKV_SLOT_TORN;
    }
    anchor_out->sequence = fkv_load_u32(&bytes[FKV_ANCHOR_SEQUENCE_OFFSET]);
    anchor_out->sector_index = sector_index;
    return FKV_SLOT_VALID;
}
