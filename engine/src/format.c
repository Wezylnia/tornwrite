#include "format.h"

#include <stddef.h>
#include <string.h>

#include "codec.h"
#include "crc32c.h"
#include "flashkv/config.h"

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

enum {
    FKV_RECORD_TYPE_OFFSET = 0,
    FKV_RECORD_KEY_LENGTH_OFFSET = 1,
    FKV_RECORD_VALUE_LENGTH_OFFSET = 2,
    FKV_RECORD_TRANSACTION_OFFSET = 4,
    FKV_RECORD_CRC_OFFSET = 8
};

enum {
    FKV_ENTRY_KIND_OFFSET = 0,
    FKV_ENTRY_KEY_LENGTH_OFFSET = 1,
    FKV_ENTRY_VALUE_LENGTH_OFFSET = 2
};

/* The CRC covers every header byte before the CRC field. */
static uint32_t sector_header_crc(const uint8_t *bytes)
{
    return fkv_crc32c_finish(fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, FKV_SECTOR_CRC_OFFSET));
}

static bool sector_header_is_erased(const uint8_t *bytes)
{
    for (size_t index = 0U; index < FKV_SECTOR_HEADER_BYTES; ++index) {
        if (bytes[index] != FKV_ERASED_BYTE) {
            return false;
        }
    }
    return true;
}

static bool sector_header_is_valid(const uint8_t *bytes)
{
    return memcmp(&bytes[FKV_SECTOR_MAGIC_OFFSET], sector_magic, sizeof(sector_magic)) == 0 &&
           bytes[FKV_SECTOR_VERSION_OFFSET] == FKV_FORMAT_VERSION &&
           (bytes[FKV_SECTOR_FLAGS_OFFSET] & ~FKV_SECTOR_FLAG_SNAPSHOT) == 0U &&
           bytes[FKV_SECTOR_PADDING_OFFSET] == 0U && bytes[FKV_SECTOR_PADDING_OFFSET + 1] == 0U &&
           fkv_load_u32(&bytes[FKV_SECTOR_SEQUENCE_OFFSET]) >= FKV_FIRST_NUMBER &&
           fkv_load_u32(&bytes[FKV_SECTOR_CRC_OFFSET]) == sector_header_crc(bytes);
}

uint32_t fkv_next_number(uint32_t number)
{
    return number == UINT32_MAX ? FKV_NUMBER_EXHAUSTED : number + 1U;
}

void fkv_sector_header_encode(const struct fkv_sector_header *header, uint8_t *bytes)
{
    fkv_copy_bytes(&bytes[FKV_SECTOR_MAGIC_OFFSET], sector_magic, sizeof(sector_magic));
    bytes[FKV_SECTOR_VERSION_OFFSET] = FKV_FORMAT_VERSION;
    bytes[FKV_SECTOR_FLAGS_OFFSET] = (uint8_t)(header->snapshot ? FKV_SECTOR_FLAG_SNAPSHOT : 0U);
    fkv_fill_bytes(&bytes[FKV_SECTOR_PADDING_OFFSET], 0U, FKV_SECTOR_PADDING_BYTES);
    fkv_store_u32(&bytes[FKV_SECTOR_SEQUENCE_OFFSET], header->sequence);
    fkv_store_u32(&bytes[FKV_SECTOR_CRC_OFFSET], sector_header_crc(bytes));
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
    header_out->sequence = fkv_load_u32(&bytes[FKV_SECTOR_SEQUENCE_OFFSET]);
    header_out->snapshot = (bytes[FKV_SECTOR_FLAGS_OFFSET] & FKV_SECTOR_FLAG_SNAPSHOT) != 0U;
    return FKV_SECTOR_VALID;
}

size_t fkv_entry_size_bytes(uint8_t key_length, uint16_t value_length)
{
    return (size_t)FKV_ENTRY_HEADER_BYTES + (size_t)key_length + (size_t)value_length;
}

/* Reports whether an entry of this kind may have these key and value lengths: a key of 1 to
 * FKV_MAX_KEY_BYTES bytes, and a value of up to FKV_MAX_VALUE_BYTES for a put or none for a delete.
 */
static bool entry_lengths_are_valid(bool is_delete, uint8_t key_length, uint16_t value_length)
{
    if (key_length < 1U || key_length > FKV_MAX_KEY_BYTES) {
        return false;
    }
    return is_delete ? value_length == 0U : value_length <= FKV_MAX_VALUE_BYTES;
}

size_t fkv_entry_encode(const struct fkv_entry_ref *entry, uint8_t *bytes)
{
    if (!entry_lengths_are_valid(entry->is_delete, entry->key_length, entry->value_length)) {
        return 0U;
    }
    bytes[FKV_ENTRY_KIND_OFFSET] = entry->is_delete ? FKV_ENTRY_DELETE : FKV_ENTRY_PUT;
    bytes[FKV_ENTRY_KEY_LENGTH_OFFSET] = entry->key_length;
    fkv_store_u16(&bytes[FKV_ENTRY_VALUE_LENGTH_OFFSET], entry->value_length);
    fkv_copy_bytes(&bytes[FKV_ENTRY_HEADER_BYTES], entry->key, entry->key_length);
    fkv_copy_bytes(&bytes[FKV_ENTRY_HEADER_BYTES + entry->key_length], entry->value,
                   entry->value_length);
    return fkv_entry_size_bytes(entry->key_length, entry->value_length);
}

size_t fkv_entry_parse(const uint8_t *bytes, size_t available_bytes,
                       struct fkv_entry_ref *entry_out)
{
    uint8_t kind = 0U;
    bool is_delete = false;
    uint8_t key_length = 0U;
    uint16_t value_length = 0U;
    size_t extent = 0U;

    if (available_bytes < FKV_ENTRY_HEADER_BYTES) {
        return 0U;
    }
    kind = bytes[FKV_ENTRY_KIND_OFFSET];
    if (kind != FKV_ENTRY_PUT && kind != FKV_ENTRY_DELETE) {
        return 0U;
    }
    is_delete = kind == FKV_ENTRY_DELETE;
    key_length = bytes[FKV_ENTRY_KEY_LENGTH_OFFSET];
    value_length = fkv_load_u16(&bytes[FKV_ENTRY_VALUE_LENGTH_OFFSET]);
    if (!entry_lengths_are_valid(is_delete, key_length, value_length)) {
        return 0U;
    }
    extent = fkv_entry_size_bytes(key_length, value_length);
    if (extent > available_bytes) {
        return 0U;
    }
    entry_out->key = &bytes[FKV_ENTRY_HEADER_BYTES];
    entry_out->value = &bytes[FKV_ENTRY_HEADER_BYTES + key_length];
    entry_out->key_length = key_length;
    entry_out->value_length = value_length;
    entry_out->is_delete = is_delete;
    return extent;
}

bool fkv_record_lengths_are_valid(uint8_t type, uint8_t key_length, uint16_t value_length)
{
    switch (type) {
    case FKV_RECORD_OPERATIONS:
        return key_length == 0U && value_length >= FKV_ENTRY_MIN_BYTES &&
               value_length <= FKV_OPERATIONS_MAX_PAYLOAD_BYTES;
    case FKV_RECORD_COMMIT:
        return key_length == 0U && value_length == FKV_COMMIT_VALUE_BYTES;
    case FKV_RECORD_SEAL:
        return key_length == 0U && value_length == 0U;
    default:
        return false;
    }
}

size_t fkv_record_size_bytes(uint8_t key_length, uint16_t value_length)
{
    return (size_t)FKV_RECORD_HEADER_BYTES + (size_t)key_length + (size_t)value_length;
}

size_t fkv_record_extent_bytes(const uint8_t *header_bytes)
{
    uint8_t type = header_bytes[FKV_RECORD_TYPE_OFFSET];
    uint8_t key_length = header_bytes[FKV_RECORD_KEY_LENGTH_OFFSET];
    uint16_t value_length = fkv_load_u16(&header_bytes[FKV_RECORD_VALUE_LENGTH_OFFSET]);

    if (!fkv_record_lengths_are_valid(type, key_length, value_length)) {
        return 0U;
    }
    return fkv_record_size_bytes(key_length, value_length);
}

/* The CRC covers the first FKV_RECORD_CRC_OFFSET header bytes and the payload that follows the
 * header. */
static uint32_t record_checksum(const uint8_t *bytes, size_t payload_bytes)
{
    uint32_t running = fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, FKV_RECORD_CRC_OFFSET);

    running = fkv_crc32c_update(running, &bytes[FKV_RECORD_HEADER_BYTES], payload_bytes);
    return fkv_crc32c_finish(running);
}

/* Reports whether the payload of payload_bytes bytes is a sequence of valid entries that fills it
 * exactly. */
static bool operations_payload_is_valid(const uint8_t *payload, size_t payload_bytes)
{
    size_t offset = 0U;

    while (offset < payload_bytes) {
        struct fkv_entry_ref entry = {0};
        size_t extent = fkv_entry_parse(&payload[offset], payload_bytes - offset, &entry);

        if (extent == 0U) {
            return false;
        }
        offset += extent;
    }
    return true;
}

enum fkv_status fkv_record_encode(const struct fkv_record *record, uint8_t *bytes)
{
    size_t payload_bytes = (size_t)record->key_length + (size_t)record->value_length;

    if (!fkv_record_lengths_are_valid(record->type, record->key_length, record->value_length)) {
        return FKV_INVALID_ARGUMENT;
    }
    if (record->type == FKV_RECORD_OPERATIONS &&
        !operations_payload_is_valid(record->value, record->value_length)) {
        return FKV_INVALID_ARGUMENT;
    }
    bytes[FKV_RECORD_TYPE_OFFSET] = record->type;
    bytes[FKV_RECORD_KEY_LENGTH_OFFSET] = record->key_length;
    fkv_store_u16(&bytes[FKV_RECORD_VALUE_LENGTH_OFFSET], record->value_length);
    fkv_store_u32(&bytes[FKV_RECORD_TRANSACTION_OFFSET], record->transaction);
    if (record->key_length > 0U) {
        fkv_copy_bytes(&bytes[FKV_RECORD_HEADER_BYTES], record->key, record->key_length);
    }
    if (record->value_length > 0U) {
        fkv_copy_bytes(&bytes[FKV_RECORD_HEADER_BYTES + record->key_length], record->value,
                       record->value_length);
    }
    fkv_store_u32(&bytes[FKV_RECORD_CRC_OFFSET], record_checksum(bytes, payload_bytes));
    return FKV_OK;
}

void fkv_operations_record_finish(uint32_t transaction, uint16_t payload_bytes, uint8_t *bytes)
{
    bytes[FKV_RECORD_TYPE_OFFSET] = FKV_RECORD_OPERATIONS;
    bytes[FKV_RECORD_KEY_LENGTH_OFFSET] = 0U;
    fkv_store_u16(&bytes[FKV_RECORD_VALUE_LENGTH_OFFSET], payload_bytes);
    fkv_store_u32(&bytes[FKV_RECORD_TRANSACTION_OFFSET], transaction);
    fkv_store_u32(&bytes[FKV_RECORD_CRC_OFFSET], record_checksum(bytes, payload_bytes));
}

size_t fkv_operations_max_records(size_t operation_count)
{
    if (operation_count == 0U) {
        return 0U;
    }
    return ((operation_count - 1U) / FKV_MAX_TRANSACTION_OPERATIONS) + 1U;
}

size_t fkv_operations_bytes_max(size_t operation_count, size_t unit_bytes)
{
    return (fkv_operations_max_records(operation_count) *
            (FKV_RECORD_HEADER_BYTES + unit_bytes - 1U)) +
           (operation_count * FKV_ENTRY_MAX_BYTES);
}

/* A slot is empty when every byte it has, up to the header size, is erased. A slot shorter than a
 * header is therefore empty only when its bytes are erased, which is the clean end of a sector. */
static bool slot_is_erased(const uint8_t *bytes, size_t available_bytes)
{
    size_t checked_bytes =
        available_bytes < FKV_RECORD_HEADER_BYTES ? available_bytes : FKV_RECORD_HEADER_BYTES;

    for (size_t index = 0U; index < checked_bytes; ++index) {
        if (bytes[index] != FKV_ERASED_BYTE) {
            return false;
        }
    }
    return true;
}

/* Checks the record at bytes in the order that keeps every read inside the available bytes: the
 * type, lengths and transaction number first, then the fit in the sector, then the CRC over the
 * payload, then the entries of an operations payload. */
static bool record_is_valid(const uint8_t *bytes, size_t available_bytes)
{
    uint8_t type = bytes[FKV_RECORD_TYPE_OFFSET];
    uint8_t key_length = bytes[FKV_RECORD_KEY_LENGTH_OFFSET];
    uint16_t value_length = fkv_load_u16(&bytes[FKV_RECORD_VALUE_LENGTH_OFFSET]);
    size_t payload_bytes = (size_t)key_length + (size_t)value_length;

    if (!fkv_record_lengths_are_valid(type, key_length, value_length) ||
        fkv_load_u32(&bytes[FKV_RECORD_TRANSACTION_OFFSET]) < FKV_FIRST_NUMBER ||
        FKV_RECORD_HEADER_BYTES + payload_bytes > available_bytes ||
        fkv_load_u32(&bytes[FKV_RECORD_CRC_OFFSET]) != record_checksum(bytes, payload_bytes)) {
        return false;
    }
    return type != FKV_RECORD_OPERATIONS ||
           operations_payload_is_valid(&bytes[FKV_RECORD_HEADER_BYTES], payload_bytes);
}

static void record_fill(const uint8_t *bytes, struct fkv_record *record_out)
{
    record_out->type = bytes[FKV_RECORD_TYPE_OFFSET];
    record_out->transaction = fkv_load_u32(&bytes[FKV_RECORD_TRANSACTION_OFFSET]);
    record_out->key_length = bytes[FKV_RECORD_KEY_LENGTH_OFFSET];
    record_out->value_length = fkv_load_u16(&bytes[FKV_RECORD_VALUE_LENGTH_OFFSET]);
    record_out->key = &bytes[FKV_RECORD_HEADER_BYTES];
    record_out->value = &bytes[FKV_RECORD_HEADER_BYTES + record_out->key_length];
}

enum fkv_slot_class fkv_record_parse(const uint8_t *bytes, size_t available_bytes,
                                     struct fkv_record *record_out)
{
    if (slot_is_erased(bytes, available_bytes)) {
        return FKV_SLOT_EMPTY;
    }
    if (available_bytes < FKV_RECORD_HEADER_BYTES || !record_is_valid(bytes, available_bytes)) {
        return FKV_SLOT_TORN;
    }
    record_fill(bytes, record_out);
    return FKV_SLOT_VALID;
}

size_t fkv_round_up(size_t size_bytes, size_t unit_bytes)
{
    size_t remainder = size_bytes % unit_bytes;
    size_t padding = unit_bytes - remainder;

    if (remainder == 0U) {
        return size_bytes;
    }
    return size_bytes > SIZE_MAX - padding ? SIZE_MAX : size_bytes + padding;
}
