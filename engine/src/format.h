#ifndef FLASHKV_SRC_FORMAT_H
#define FLASHKV_SRC_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flashkv/config.h"
#include "flashkv/status.h"

/* Disk format v3 (docs/disk-format.md): the sector header, the record header, the entries of an
 * operations record, the packing bounds, and the classification of the bytes read from flash. Every
 * multi-byte field is little-endian. */

/* The value of every byte of an erased sector. */
#define FKV_ERASED_BYTE          0xFFU
#define FKV_SECTOR_HEADER_BYTES  16U
#define FKV_RECORD_HEADER_BYTES  12U
#define FKV_FORMAT_VERSION       3U
#define FKV_SECTOR_FLAG_SNAPSHOT 0x01U
#define FKV_COMMIT_VALUE_BYTES   4U

/* Sector sequence numbers and transaction numbers run from FKV_FIRST_NUMBER to UINT32_MAX. No
 * header or record carries 0, so a counter holds FKV_NUMBER_EXHAUSTED once its numbers are used
 * up. */
#define FKV_FIRST_NUMBER     1U
#define FKV_NUMBER_EXHAUSTED 0U

/* An entry is one operation inside an operations record: its kind, its key length, its value length
 * as two bytes, then its key and its value. A delete has no value. */
#define FKV_ENTRY_HEADER_BYTES 4U
#define FKV_ENTRY_PUT          0x01U
#define FKV_ENTRY_DELETE       0x02U
#define FKV_ENTRY_MAX_BYTES    (FKV_ENTRY_HEADER_BYTES + FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES)
#define FKV_ENTRY_MIN_BYTES    (FKV_ENTRY_HEADER_BYTES + 1U)

/* The payload of an operations record holds at most the entries of one largest transaction. */
#define FKV_OPERATIONS_MAX_PAYLOAD_BYTES                                                           \
    ((size_t)FKV_MAX_TRANSACTION_OPERATIONS * FKV_ENTRY_MAX_BYTES)
/* Every entry fits the payload of a record, so the packing of records always takes at least one
 * entry; the greedy loops of store_log.c rely on it to advance. */
_Static_assert(FKV_ENTRY_MAX_BYTES <= FKV_OPERATIONS_MAX_PAYLOAD_BYTES,
               "an entry fits the payload of an operations record");
/* The largest record: its header and its largest payload. */
#define FKV_MAX_RECORD_BYTES (FKV_RECORD_HEADER_BYTES + FKV_OPERATIONS_MAX_PAYLOAD_BYTES)

enum fkv_sector_class { FKV_SECTOR_ERASED, FKV_SECTOR_VALID, FKV_SECTOR_GARBAGE };

/* Record types: the first byte of every record. */
#define FKV_RECORD_OPERATIONS 0x05U
#define FKV_RECORD_COMMIT     0x03U
#define FKV_RECORD_SEAL       0x04U

enum fkv_slot_class { FKV_SLOT_EMPTY, FKV_SLOT_VALID, FKV_SLOT_TORN };

struct fkv_sector_header {
    uint32_t sequence;
    bool snapshot;
};

/* A record. For an operations record, value is the payload, its entries, and value_length its
 * length; for a commit, value is its count. */
struct fkv_record {
    const uint8_t *key;
    const uint8_t *value;
    uint32_t transaction;
    uint16_t value_length;
    uint8_t type;
    uint8_t key_length;
};

/* An entry, as it is read from or written to a payload. key and value point to the bytes of the
 * entry, and value is empty for a delete. */
struct fkv_entry_ref {
    const uint8_t *key;
    const uint8_t *value;
    uint16_t value_length;
    uint8_t key_length;
    bool is_delete;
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

/* Returns true when type, one of the FKV_RECORD_* codes, may have these key and value lengths. For
 * an operations record the value length is the payload length, which holds at least one entry and
 * at most FKV_OPERATIONS_MAX_PAYLOAD_BYTES. A code that is not defined yields false. */
bool fkv_record_lengths_are_valid(uint8_t type, uint8_t key_length, uint16_t value_length);

/* Returns the size of a record with these lengths, before padding to a program unit. */
size_t fkv_record_size_bytes(uint8_t key_length, uint16_t value_length);

/* Returns the size of the record that the FKV_RECORD_HEADER_BYTES bytes at header_bytes describe,
 * before padding. Returns 0 when the type or the lengths in the header are not valid. */
size_t fkv_record_extent_bytes(const uint8_t *header_bytes);

/* Writes the record, CRC included, to bytes. bytes must hold fkv_record_size_bytes bytes for the
 * record's lengths. key must point to key_length bytes and value to value_length bytes, unless the
 * length is zero. Returns FKV_INVALID_ARGUMENT, writing nothing, when the lengths are not valid
 * for the type, or when an operations payload is not a sequence of valid entries. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_record_encode(const struct fkv_record *record,
                                                         uint8_t *bytes);

/* Writes the header and the CRC of an operations record of transaction, whose payload of
 * payload_bytes bytes already lies at FKV_RECORD_HEADER_BYTES in bytes. The payload is not
 * checked. */
void fkv_operations_record_finish(uint32_t transaction, uint16_t payload_bytes, uint8_t *bytes);

/* Writes the entry, which holds its kind, its key length, its value length and its key and value,
 * to bytes, and returns its size. Returns 0, writing nothing, when the entry is not valid: a key
 * outside 1 to FKV_MAX_KEY_BYTES, a put value above FKV_MAX_VALUE_BYTES, or a delete with a value.
 * bytes must hold FKV_ENTRY_MAX_BYTES. */
size_t fkv_entry_encode(const struct fkv_entry_ref *entry, uint8_t *bytes);

/* Reads the entry at the start of bytes, of available_bytes, into entry_out and returns its size.
 * Returns 0 when the bytes do not start with a valid entry. entry_out's key and value point into
 * bytes. */
size_t fkv_entry_parse(const uint8_t *bytes, size_t available_bytes,
                       struct fkv_entry_ref *entry_out);

/* Returns the size of an entry with these lengths, before any padding. */
size_t fkv_entry_size_bytes(uint8_t key_length, uint16_t value_length);

/* Returns the most records that n operations take when packed by payload cap: a record that is not
 * last holds at least FKV_MAX_TRANSACTION_OPERATIONS entries. Returns 0 for n of 0. */
size_t fkv_operations_max_records(size_t operation_count);

/* Returns an upper bound on the bytes of the records of n operations of any sizes, each rounded up
 * to a program unit of unit_bytes: each record adds its header and at most unit_bytes - 1 bytes
 * of padding, and the entries add at most FKV_ENTRY_MAX_BYTES each. */
size_t fkv_operations_bytes_max(size_t operation_count, size_t unit_bytes);

/* Classifies the slot at bytes as empty, valid or torn. available_bytes is the distance from bytes
 * to the end of the sector. A slot of 0 available bytes is empty, since it has no byte to compare,
 * and a slot shorter than a record header is empty only when all its bytes are erased. A valid
 * record fills record_out, and its key and value point into bytes. */
enum fkv_slot_class fkv_record_parse(const uint8_t *bytes, size_t available_bytes,
                                     struct fkv_record *record_out);

/* Returns size_bytes rounded up to a multiple of unit_bytes, which must not be zero. A multiple
 * that does not fit in size_t gives SIZE_MAX, which no sector holds. */
size_t fkv_round_up(size_t size_bytes, size_t unit_bytes);

#endif
