#ifndef FLASHKV_SRC_FORMAT_H
#define FLASHKV_SRC_FORMAT_H

#include <stdbool.h>
#include <stdint.h>

/* Disk format v1 (docs/disk-format.md): the sector header and the classification of the bytes that
 * stand for a sector header on flash. Every multi-byte field is little-endian. */

#define FKV_SECTOR_HEADER_BYTES  16U
#define FKV_FORMAT_VERSION       1U
#define FKV_SECTOR_FLAG_SNAPSHOT 0x01U

enum fkv_sector_class { FKV_SECTOR_ERASED, FKV_SECTOR_VALID, FKV_SECTOR_GARBAGE };

struct fkv_sector_header {
    uint32_t sequence;
    bool snapshot;
};

/* Writes the FKV_SECTOR_HEADER_BYTES header bytes of a sector, CRC included. bytes must point to
 * FKV_SECTOR_HEADER_BYTES writable bytes. */
void fkv_sector_header_encode(const struct fkv_sector_header *header, uint8_t *bytes);

/* Classifies the FKV_SECTOR_HEADER_BYTES bytes at bytes as erased, valid or garbage. Writes the
 * decoded header to header_out only when the class is FKV_SECTOR_VALID. bytes and header_out must
 * not be NULL. */
enum fkv_sector_class fkv_sector_header_parse(const uint8_t *bytes,
                                              struct fkv_sector_header *header_out);

#endif
