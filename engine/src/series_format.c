#include "series_format.h"

#include "codec.h"
#include "crc32c.h"
#include "format.h"

/* Byte offsets of the sector header: the magic, the format version, the flags, the padding, the
 * sequence number and the CRC32C. */
#define FKV_SERIES_MAGIC_BYTES            4U
#define FKV_SERIES_VERSION_OFFSET         4U
#define FKV_SERIES_FLAGS_OFFSET           5U
#define FKV_SERIES_PADDING_BYTES          2U
#define FKV_SERIES_SECTOR_SEQUENCE_OFFSET 8U
#define FKV_SERIES_SECTOR_CRC_OFFSET      12U
/* The format version that this code writes and accepts. */
#define FKV_SERIES_FORMAT_VERSION 1U

/* Byte offsets of the record header: the sequence number, the timestamp, the data length and the
 * CRC32C of the header and the data. */
#define FKV_SERIES_RECORD_SEQUENCE_OFFSET  0U
#define FKV_SERIES_RECORD_TIMESTAMP_OFFSET 4U
#define FKV_SERIES_RECORD_TIMESTAMP_BYTES  8U
#define FKV_SERIES_RECORD_LENGTH_OFFSET    12U
#define FKV_SERIES_RECORD_LENGTH_BYTES     2U
#define FKV_SERIES_RECORD_CRC_OFFSET       14U
#define FKV_SERIES_RECORD_CRC_BYTES        4U

/* The magic FKS1 that opens every sector header of the time-series store. */
static const uint8_t series_magic[FKV_SERIES_MAGIC_BYTES] = {0x46U, 0x4BU, 0x53U, 0x31U};

/* Writes the low width_bytes bytes of value into bytes, least significant byte first. */
static void store_little_endian(uint8_t *bytes, uint64_t value, size_t width_bytes)
{
    for (size_t index = 0U; index < width_bytes; ++index) {
        bytes[index] = (uint8_t)(value >> (8U * index));
    }
}

/* Reads width_bytes bytes at bytes as an unsigned integer, least significant byte first. */
static uint64_t load_little_endian(const uint8_t *bytes, size_t width_bytes)
{
    uint64_t value = 0U;

    for (size_t index = width_bytes; index > 0U; --index) {
        value = (value << 8U) | bytes[index - 1U];
    }
    return value;
}

static uint32_t series_sector_header_crc(const uint8_t *bytes)
{
    return fkv_crc32c_finish(
        fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, FKV_SERIES_SECTOR_CRC_OFFSET));
}

static bool sector_magic_matches(const uint8_t *bytes)
{
    for (size_t index = 0U; index < FKV_SERIES_MAGIC_BYTES; ++index) {
        if (bytes[index] != series_magic[index]) {
            return false;
        }
    }
    return true;
}

/* Returns true when the flags byte and the padding of a sector header are all zero. */
static bool flags_and_padding_are_zero(const uint8_t *bytes)
{
    for (size_t index = FKV_SERIES_FLAGS_OFFSET;
         index < FKV_SERIES_FLAGS_OFFSET + 1U + FKV_SERIES_PADDING_BYTES; ++index) {
        if (bytes[index] != 0U) {
            return false;
        }
    }
    return true;
}

/* The CRC32C of the record header up to its CRC field, then of the data. */
static uint32_t record_crc(const uint8_t *bytes, size_t data_length)
{
    uint32_t running = fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, FKV_SERIES_RECORD_CRC_OFFSET);

    running = fkv_crc32c_update(running, &bytes[FKV_SERIES_RECORD_HEADER_BYTES], data_length);
    return fkv_crc32c_finish(running);
}

void fkv_series_sector_header_encode(const struct fkv_series_sector_header *header, uint8_t *bytes)
{
    fkv_copy_bytes(bytes, series_magic, FKV_SERIES_MAGIC_BYTES);
    bytes[FKV_SERIES_VERSION_OFFSET] = FKV_SERIES_FORMAT_VERSION;
    fkv_fill_bytes(&bytes[FKV_SERIES_FLAGS_OFFSET], 0U, 1U + FKV_SERIES_PADDING_BYTES);
    store_little_endian(&bytes[FKV_SERIES_SECTOR_SEQUENCE_OFFSET], header->sequence, 4U);
    store_little_endian(&bytes[FKV_SERIES_SECTOR_CRC_OFFSET], series_sector_header_crc(bytes), 4U);
}

bool fkv_series_sector_header_parse(const uint8_t *bytes,
                                    struct fkv_series_sector_header *header_out)
{
    const uint64_t sequence = load_little_endian(&bytes[FKV_SERIES_SECTOR_SEQUENCE_OFFSET], 4U);

    if (!sector_magic_matches(bytes) ||
        bytes[FKV_SERIES_VERSION_OFFSET] != FKV_SERIES_FORMAT_VERSION ||
        !flags_and_padding_are_zero(bytes) || sequence < 1U ||
        load_little_endian(&bytes[FKV_SERIES_SECTOR_CRC_OFFSET], 4U) !=
            series_sector_header_crc(bytes)) {
        return false;
    }
    header_out->sequence = (uint32_t)sequence;
    return true;
}

bool fkv_series_sector_header_is_erased(const uint8_t *bytes)
{
    for (size_t index = 0U; index < FKV_SERIES_SECTOR_HEADER_BYTES; ++index) {
        if (bytes[index] != 0xFFU) {
            return false;
        }
    }
    return true;
}

size_t fkv_series_record_size_bytes(size_t data_length)
{
    return FKV_SERIES_RECORD_HEADER_BYTES + data_length;
}

size_t fkv_series_slot_bytes(size_t program_unit_bytes)
{
    return fkv_round_up(fkv_series_record_size_bytes(FKV_SERIES_MAX_DATA_BYTES),
                        program_unit_bytes);
}

size_t fkv_series_slots_per_sector(size_t sector_bytes, size_t program_unit_bytes)
{
    const size_t header_bytes = fkv_round_up(FKV_SERIES_SECTOR_HEADER_BYTES, program_unit_bytes);

    if (sector_bytes <= header_bytes) {
        return 0U;
    }
    return (sector_bytes - header_bytes) / fkv_series_slot_bytes(program_unit_bytes);
}

size_t fkv_series_guaranteed_capacity(size_t sector_count, size_t slots_per_sector)
{
    if (sector_count == 0U) {
        return 0U;
    }
    return (sector_count - 1U) * slots_per_sector;
}

enum fkv_status fkv_series_record_encode(const struct fkv_series_record *record, uint8_t *bytes)
{
    if (record->data_length > FKV_SERIES_MAX_DATA_BYTES) {
        return FKV_INVALID_ARGUMENT;
    }
    store_little_endian(&bytes[FKV_SERIES_RECORD_SEQUENCE_OFFSET], record->sequence, 4U);
    store_little_endian(&bytes[FKV_SERIES_RECORD_TIMESTAMP_OFFSET], record->timestamp_ms,
                        FKV_SERIES_RECORD_TIMESTAMP_BYTES);
    store_little_endian(&bytes[FKV_SERIES_RECORD_LENGTH_OFFSET], record->data_length,
                        FKV_SERIES_RECORD_LENGTH_BYTES);
    fkv_copy_bytes(&bytes[FKV_SERIES_RECORD_HEADER_BYTES], record->data, record->data_length);
    store_little_endian(&bytes[FKV_SERIES_RECORD_CRC_OFFSET],
                        record_crc(bytes, record->data_length), FKV_SERIES_RECORD_CRC_BYTES);
    return FKV_OK;
}

bool fkv_series_record_parse(const uint8_t *bytes, size_t available_bytes,
                             struct fkv_series_record *record_out)
{
    size_t data_length = 0U;

    if (available_bytes < FKV_SERIES_RECORD_HEADER_BYTES) {
        return false;
    }
    data_length = (size_t)load_little_endian(&bytes[FKV_SERIES_RECORD_LENGTH_OFFSET],
                                             FKV_SERIES_RECORD_LENGTH_BYTES);
    if (data_length > FKV_SERIES_MAX_DATA_BYTES ||
        available_bytes - FKV_SERIES_RECORD_HEADER_BYTES < data_length ||
        (uint32_t)load_little_endian(&bytes[FKV_SERIES_RECORD_CRC_OFFSET],
                                     FKV_SERIES_RECORD_CRC_BYTES) !=
            record_crc(bytes, data_length)) {
        return false;
    }
    record_out->sequence =
        (uint32_t)load_little_endian(&bytes[FKV_SERIES_RECORD_SEQUENCE_OFFSET], 4U);
    record_out->timestamp_ms = load_little_endian(&bytes[FKV_SERIES_RECORD_TIMESTAMP_OFFSET],
                                                  FKV_SERIES_RECORD_TIMESTAMP_BYTES);
    record_out->data = &bytes[FKV_SERIES_RECORD_HEADER_BYTES];
    record_out->data_length = data_length;
    return true;
}
