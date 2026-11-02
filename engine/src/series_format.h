#ifndef FKV_SERIES_FORMAT_H
#define FKV_SERIES_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flashkv/status.h"

/* Bytes of the sector header of the time-series store: the magic, the format version, the flags,
 * two bytes of padding, the sector sequence number and the CRC32C of the first 12 bytes. */
#define FKV_SERIES_SECTOR_HEADER_BYTES 16U
/* Bytes of a record header: the sequence number, the timestamp, the data length and the CRC32C. */
#define FKV_SERIES_RECORD_HEADER_BYTES 18U
/* The largest data of one record. */
#define FKV_SERIES_MAX_DATA_BYTES 64U

struct fkv_series_sector_header {
    uint32_t sequence;
};

/* A record to encode, or a record parsed from flash: its data points into the bytes it was read
 * from. */
struct fkv_series_record {
    uint32_t sequence;
    uint64_t timestamp_ms;
    const uint8_t *data;
    size_t data_length;
};

/* Writes the sector header of header into the first FKV_SERIES_SECTOR_HEADER_BYTES bytes of bytes.
 */
void fkv_series_sector_header_encode(const struct fkv_series_sector_header *header, uint8_t *bytes);

/* Parses the sector header at bytes into header_out. Returns false when the magic, the version, the
 * flags, the padding, the sequence number or the CRC does not match, and leaves header_out
 * unchanged. */
bool fkv_series_sector_header_parse(const uint8_t *bytes,
                                    struct fkv_series_sector_header *header_out);

/* Returns true when all FKV_SERIES_SECTOR_HEADER_BYTES bytes at bytes are 0xFF. */
bool fkv_series_sector_header_is_erased(const uint8_t *bytes);

/* Returns the bytes of a record with data_length bytes of data, before its padding to a program
 * unit. */
size_t fkv_series_record_size_bytes(size_t data_length);

/* Returns the bytes of a record slot: a record of the largest data, rounded up to
 * program_unit_bytes, which is at least 1. */
size_t fkv_series_slot_bytes(size_t program_unit_bytes);

/* Returns the record slots of a sector of sector_bytes. The header is rounded up to
 * program_unit_bytes, and the slots fill the bytes after it. A sector no longer than its header
 * holds no slot. */
size_t fkv_series_slots_per_sector(size_t sector_bytes, size_t program_unit_bytes);

/* Returns the records that a ring of sector_count sectors of slots_per_sector slots guarantees. The
 * ring erases one sector to make room, so the guarantee is (sector_count - 1) * slots_per_sector,
 * and 0 for no sector. */
size_t fkv_series_guaranteed_capacity(size_t sector_count, size_t slots_per_sector);

/* Writes record into the first fkv_series_record_size_bytes(record->data_length) bytes of bytes.
 * Returns FKV_INVALID_ARGUMENT, and writes nothing, when the data is longer than
 * FKV_SERIES_MAX_DATA_BYTES. */
FKV_WARN_UNUSED_RESULT enum fkv_status
fkv_series_record_encode(const struct fkv_series_record *record, uint8_t *bytes);

/* Parses the record at the start of bytes, of available_bytes, into record_out. Returns false when
 * the record is cut short by available_bytes, its data length is above FKV_SERIES_MAX_DATA_BYTES,
 * or its CRC does not match. */
bool fkv_series_record_parse(const uint8_t *bytes, size_t available_bytes,
                             struct fkv_series_record *record_out);

#endif
