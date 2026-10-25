#ifndef FLASHKV_SRC_ANCHOR_H
#define FLASHKV_SRC_ANCHOR_H

#include <stddef.h>
#include <stdint.h>

#include "format.h"

/* The anchor records of format v2 (docs/disk-format.md, "Anchor sectors"). Each anchor names a
 * snapshot by its sequence number and its data sector index, so that the open can start its walk
 * there. */

/* The bytes of one anchor record: the sequence number and the data sector index, both little-endian
 * u32, then the CRC32C of those eight bytes, also little-endian. */
#define FKV_ANCHOR_RECORD_BYTES 12U

/* The last sectors of a device are the anchor sectors; the others are the data pool. */
#define FKV_ANCHOR_SECTOR_COUNT 2U

struct fkv_anchor {
    uint32_t sequence;
    uint32_t sector_index;
};

/* Writes the FKV_ANCHOR_RECORD_BYTES bytes of anchor, checksum included. bytes must point to that
 * many writable bytes. */
void fkv_anchor_encode(const struct fkv_anchor *anchor, uint8_t *bytes);

/* Classifies the FKV_ANCHOR_RECORD_BYTES bytes at bytes of an anchor slot as empty, when every byte
 * is erased, valid, or torn. A valid anchor names a data sector below data_sector_count and fills
 * anchor_out; any other record is torn, and anchor_out is then left unchanged. */
enum fkv_slot_class fkv_anchor_parse(const uint8_t *bytes, size_t data_sector_count,
                                     struct fkv_anchor *anchor_out);

#endif
