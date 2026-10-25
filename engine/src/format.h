#ifndef FLASHKV_SRC_FORMAT_H
#define FLASHKV_SRC_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flashkv/status.h"

/* Disk format v2 (docs/disk-format.md): the sector header, the record header, and the
 * classification of the bytes read from flash. Every multi-byte field is little-endian. */

/* The value of every byte of an erased sector. */
#define FKV_ERASED_BYTE          0xFFU
#define FKV_SECTOR_HEADER_BYTES  16U
#define FKV_RECORD_HEADER_BYTES  12U
#define FKV_FORMAT_VERSION       2U
#define FKV_SECTOR_FLAG_SNAPSHOT 0x01U
#define FKV_COMMIT_VALUE_BYTES   4U

/* Sector sequence numbers and transaction numbers run from FKV_FIRST_NUMBER to UINT32_MAX. No
 * header or record carries 0, so a counter holds FKV_NUMBER_EXHAUSTED once its numbers are used
 * up. */
#define FKV_FIRST_NUMBER     1U
#define FKV_NUMBER_EXHAUSTED 0U

enum fkv_sector_class { FKV_SECTOR_ERASED, FKV_SECTOR_VALID, FKV_SECTOR_GARBAGE };

/* Record types: the first byte of every record. */
#define FKV_RECORD_PUT    0x01U
#define FKV_RECORD_DELETE 0x02U
#define FKV_RECORD_COMMIT 0x03U
#define FKV_RECORD_SEAL   0x04U

enum fkv_slot_class { FKV_SLOT_EMPTY, FKV_SLOT_VALID, FKV_SLOT_TORN };

struct fkv_sector_header {
    uint32_t sequence;
    bool snapshot;
};

struct fkv_record {
    const uint8_t *key;
    const uint8_t *value;
    uint32_t transaction;
    uint16_t value_length;
    uint8_t type;
    uint8_t key_length;
};

/* Returns the number after number, or FKV_NUMBER_EXHAUSTED when number is UINT32_MAX. */
uint32_t fkv_next_number(uint32_t number);

/* Writes the FKV_SECTOR_HEADER_BYTES header bytes of a sector, CRC included. bytes must point to
 * FKV_SECTOR_HEADER_BYTES writable bytes. */
void fkv_sector_header_encode(const struct fkv_sector_header *header, uint8_t *bytes);

/* Classifies the FKV_SECTOR_HEADER_BYTES bytes at bytes as erased, valid or garbage. Writes the
 * decoded header to header_out only when the class is FKV_SECTOR_VALID. bytes and header_out must
 * not be NULL. */
enum fkv_sector_class fkv_sector_header_parse(const uint8_t *bytes,
                                              struct fkv_sector_header *header_out);

/* Returns true when type, one of the FKV_RECORD_* codes, may have these key and value lengths. A
 * code that is not defined yields false. */
bool fkv_record_lengths_are_valid(uint8_t type, uint8_t key_length, uint16_t value_length);

/* Returns the size of a record with these lengths, before padding to a program unit. */
size_t fkv_record_size_bytes(uint8_t key_length, uint16_t value_length);

/* Returns the size of the record that the FKV_RECORD_HEADER_BYTES bytes at header_bytes describe,
 * before padding. Returns 0 when the type or the lengths in the header are not valid. */
size_t fkv_record_extent_bytes(const uint8_t *header_bytes);

/* Writes the record, CRC included, to bytes. bytes must hold fkv_record_size_bytes bytes for the
 * record's lengths. key must point to key_length bytes and value to value_length bytes, unless the
 * length is zero. Returns FKV_INVALID_ARGUMENT, writing nothing, when the lengths are not valid
 * for the type. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_record_encode(const struct fkv_record *record,
                                                         uint8_t *bytes);

/* Classifies the slot at bytes as empty, valid or torn. available_bytes is the distance from bytes
 * to the end of the sector and is at least 1. A valid record fills record_out, and its key and
 * value point into bytes. */
enum fkv_slot_class fkv_record_parse(const uint8_t *bytes, size_t available_bytes,
                                     struct fkv_record *record_out);

/* Returns size_bytes rounded up to a multiple of unit_bytes, which must not be zero. A multiple
 * that does not fit in size_t gives SIZE_MAX, which no sector holds. */
size_t fkv_round_up(size_t size_bytes, size_t unit_bytes);

#endif
