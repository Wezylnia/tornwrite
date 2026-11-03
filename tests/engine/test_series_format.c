#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <unity.h>

#include "flashkv/status.h"
#include "inexact_assertions.h"
#include "input_generator.h"
#include "series_format.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* The sector header of sequence 3: the magic FKS1, format version 1, flags 0, padding 00 00, the
 * sequence number, and the CRC32C of bytes 0 to 11, which was computed outside the engine. */
static void test_series_sector_header_encodes_the_magic_version_and_sequence_as_literal_bytes(void)
{
    static const uint8_t expected[FKV_SERIES_SECTOR_HEADER_BYTES] = {
        0x46U, 0x4BU, 0x53U, 0x31U, 0x01U, 0x00U, 0x00U, 0x00U,
        0x03U, 0x00U, 0x00U, 0x00U, 0x3DU, 0xAAU, 0x9DU, 0x23U};
    const struct fkv_series_sector_header header = {3U};
    uint8_t bytes[FKV_SERIES_SECTOR_HEADER_BYTES];

    fkv_series_sector_header_encode(&header, bytes);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, bytes, FKV_SERIES_SECTOR_HEADER_BYTES);
}

static void test_series_sector_header_parses_its_own_encoding(void)
{
    const struct fkv_series_sector_header header = {3U};
    struct fkv_series_sector_header parsed = {0U};
    uint8_t bytes[FKV_SERIES_SECTOR_HEADER_BYTES];

    fkv_series_sector_header_encode(&header, bytes);
    TEST_ASSERT_TRUE(fkv_series_sector_header_parse(bytes, &parsed));
    TEST_ASSERT_EQUAL_UINT32(3U, parsed.sequence);
}

static void test_series_sector_header_with_a_damaged_byte_is_refused(void)
{
    const struct fkv_series_sector_header header = {3U};
    struct fkv_series_sector_header parsed = {0U};
    uint8_t bytes[FKV_SERIES_SECTOR_HEADER_BYTES];

    fkv_series_sector_header_encode(&header, bytes);
    bytes[9] ^= 0x01U;
    TEST_ASSERT_FALSE(fkv_series_sector_header_parse(bytes, &parsed));
}

static void test_series_sector_header_is_erased_only_when_all_its_bytes_are_ones(void)
{
    const struct fkv_series_sector_header header = {3U};
    uint8_t bytes[FKV_SERIES_SECTOR_HEADER_BYTES];

    memset(bytes, 0xFF, sizeof(bytes));
    TEST_ASSERT_TRUE(fkv_series_sector_header_is_erased(bytes));
    fkv_series_sector_header_encode(&header, bytes);
    TEST_ASSERT_FALSE(fkv_series_sector_header_is_erased(bytes));
}

/* A record of sequence 7 at the timestamp 0x0102030405060708 with the data abc. The CRC32C covers
 * the 14 header bytes before it and the data; it was computed outside the engine. */
static void test_series_record_encodes_the_timestamp_little_endian_and_its_crc(void)
{
    static const uint8_t expected[FKV_SERIES_RECORD_HEADER_BYTES + 3U] = {
        0x07U, 0x00U, 0x00U, 0x00U, 0x08U, 0x07U, 0x06U, 0x05U, 0x04U, 0x03U, 0x02U,
        0x01U, 0x03U, 0x00U, 0x91U, 0xA7U, 0x1DU, 0xE4U, 0x61U, 0x62U, 0x63U};
    const uint8_t data[3] = {0x61U, 0x62U, 0x63U};
    const struct fkv_series_record record = {7U, UINT64_C(0x0102030405060708), data, 3U};
    uint8_t bytes[FKV_SERIES_RECORD_HEADER_BYTES + 3U];

    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_record_encode(&record, bytes));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, bytes, sizeof(expected));
}

/* The bounds of the data: no data gives an 18-byte record, and the largest record of 64 bytes of
 * data an 82-byte one. Sequence 1 at timestamp 0 with no data, and sequence 9 at timestamp
 * 0x0123456789ABCDEF with 64 bytes of 0x5A. Both CRCs were computed outside the engine. */
static void test_series_record_at_the_data_bounds_encodes_as_literal_bytes(void)
{
    static const uint8_t empty[FKV_SERIES_RECORD_HEADER_BYTES] = {
        0x01U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
        0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0xB7U, 0x62U, 0x6CU, 0x22U};
    static const uint8_t full_header[FKV_SERIES_RECORD_HEADER_BYTES] = {
        0x09U, 0x00U, 0x00U, 0x00U, 0xEFU, 0xCDU, 0xABU, 0x89U, 0x67U,
        0x45U, 0x23U, 0x01U, 0x40U, 0x00U, 0xA2U, 0x4BU, 0x70U, 0x67U};
    uint8_t data[FKV_SERIES_MAX_DATA_BYTES];
    uint8_t bytes[FKV_SERIES_RECORD_HEADER_BYTES + FKV_SERIES_MAX_DATA_BYTES];
    const struct fkv_series_record no_data = {1U, 0U, data, 0U};
    const struct fkv_series_record full = {9U, UINT64_C(0x0123456789ABCDEF), data,
                                           FKV_SERIES_MAX_DATA_BYTES};

    memset(data, 0x5A, sizeof(data));
    TEST_ASSERT_EQUAL_size_t(18U, fkv_series_record_size_bytes(0U));
    TEST_ASSERT_EQUAL_size_t(82U, fkv_series_record_size_bytes(64U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_record_encode(&no_data, bytes));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(empty, bytes, sizeof(empty));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_record_encode(&full, bytes));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(full_header, bytes, sizeof(full_header));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(data, &bytes[FKV_SERIES_RECORD_HEADER_BYTES],
                                 FKV_SERIES_MAX_DATA_BYTES);
}

static void test_series_record_with_data_one_byte_past_the_bound_is_refused(void)
{
    uint8_t data[FKV_SERIES_MAX_DATA_BYTES + 1U];
    uint8_t bytes[FKV_SERIES_RECORD_HEADER_BYTES + FKV_SERIES_MAX_DATA_BYTES + 1U];
    const struct fkv_series_record record = {1U, 0U, data, FKV_SERIES_MAX_DATA_BYTES + 1U};

    memset(data, 0U, sizeof(data));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_series_record_encode(&record, bytes));
}

static void test_series_record_parses_back_what_it_encoded(void)
{
    const uint8_t data[3] = {0x61U, 0x62U, 0x63U};
    const struct fkv_series_record record = {7U, UINT64_C(0x0102030405060708), data, 3U};
    struct fkv_series_record parsed = {0U, 0U, NULL, 0U};
    uint8_t bytes[FKV_SERIES_RECORD_HEADER_BYTES + 3U];

    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_record_encode(&record, bytes));
    TEST_ASSERT_TRUE(fkv_series_record_parse(bytes, sizeof(bytes), &parsed));
    TEST_ASSERT_EQUAL_UINT32(7U, parsed.sequence);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x0102030405060708), parsed.timestamp_ms);
    TEST_ASSERT_EQUAL_size_t(3U, parsed.data_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(data, parsed.data, 3U);
}

static void test_series_record_with_a_damaged_data_byte_is_refused(void)
{
    const uint8_t data[3] = {0x61U, 0x62U, 0x63U};
    const struct fkv_series_record record = {7U, UINT64_C(0x0102030405060708), data, 3U};
    struct fkv_series_record parsed = {0U, 0U, NULL, 0U};
    uint8_t bytes[FKV_SERIES_RECORD_HEADER_BYTES + 3U];

    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_record_encode(&record, bytes));
    bytes[FKV_SERIES_RECORD_HEADER_BYTES + 1U] ^= 0x10U;
    TEST_ASSERT_FALSE(fkv_series_record_parse(bytes, sizeof(bytes), &parsed));
}

static void test_series_record_cut_short_of_its_data_is_refused(void)
{
    const uint8_t data[3] = {0x61U, 0x62U, 0x63U};
    const struct fkv_series_record record = {7U, UINT64_C(0x0102030405060708), data, 3U};
    struct fkv_series_record parsed = {0U, 0U, NULL, 0U};
    uint8_t bytes[FKV_SERIES_RECORD_HEADER_BYTES + 3U];

    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_record_encode(&record, bytes));
    TEST_ASSERT_FALSE(fkv_series_record_parse(bytes, sizeof(bytes) - 1U, &parsed));
}

static void test_series_slot_bytes_rounds_the_record_up_to_the_program_unit(void)
{
    /* A record of the largest data is 18 + 64 = 82 bytes. */
    TEST_ASSERT_EQUAL_size_t(82U, fkv_series_slot_bytes(1U));
    TEST_ASSERT_EQUAL_size_t(84U, fkv_series_slot_bytes(4U));
    TEST_ASSERT_EQUAL_size_t(96U, fkv_series_slot_bytes(16U));
}

static void test_series_slots_per_sector_counts_whole_slots_after_the_header(void)
{
    /* A 4096-byte sector holds 4096 - 16 = 4080 bytes after its header: 4080 / 82 is 49 for a
     * program unit of 1 byte, 4080 / 84 is 48 for 4 bytes, and 4080 / 96 is 42 for 16 bytes. */
    TEST_ASSERT_EQUAL_size_t(49U, fkv_series_slots_per_sector(4096U, 1U));
    TEST_ASSERT_EQUAL_size_t(48U, fkv_series_slots_per_sector(4096U, 4U));
    TEST_ASSERT_EQUAL_size_t(42U, fkv_series_slots_per_sector(4096U, 16U));
}

static void test_series_slots_per_sector_at_the_bounds_of_one_slot(void)
{
    /* One slot of 82 bytes fits after the 16-byte header in 98 bytes and not in 97. A sector that
     * is no longer than its header holds no slot. */
    TEST_ASSERT_EQUAL_size_t(1U, fkv_series_slots_per_sector(98U, 1U));
    TEST_ASSERT_EQUAL_size_t(0U, fkv_series_slots_per_sector(97U, 1U));
    TEST_ASSERT_EQUAL_size_t(0U, fkv_series_slots_per_sector(16U, 1U));
    TEST_ASSERT_EQUAL_size_t(0U, fkv_series_slots_per_sector(10U, 1U));
}

static void test_series_guaranteed_capacity_counts_all_sectors_but_one(void)
{
    /* The ring erases one sector to make room, so the guarantee covers the other N - 1 sectors:
     * 15 * 49 = 735 records for 16 sectors of 49 slots. */
    TEST_ASSERT_EQUAL_size_t(735U, fkv_series_guaranteed_capacity(16U, 49U));
    TEST_ASSERT_EQUAL_size_t(49U, fkv_series_guaranteed_capacity(2U, 49U));
    TEST_ASSERT_EQUAL_size_t(0U, fkv_series_guaranteed_capacity(1U, 49U));
    TEST_ASSERT_EQUAL_size_t(0U, fkv_series_guaranteed_capacity(0U, 49U));
}

/* The generated-input tests check the codec against a model of the layout in docs/disk-format.md,
 * written in this file. Each case is checked by the model's bytes, by parsing back to its input,
 * and by refusing a single-bit change, which a CRC32C always detects. The literal byte tests above
 * fix the layout itself. */

static const uint64_t generated_seeds[] = {UINT64_C(0x5EED1), UINT64_C(0xC0DEC), UINT64_C(0x7AB1E)};
#define GENERATED_SEED_COUNT       (sizeof(generated_seeds) / sizeof(generated_seeds[0]))
#define GENERATED_CASES_PER_SEED   200U
#define MODEL_SECTOR_HEADER_BYTES  16U
#define MODEL_RECORD_HEADER_BYTES  18U
#define MODEL_RECORD_CRC_OFFSET    14U
#define MODEL_MAX_DATA_BYTES       64U
#define MODEL_LONGEST_RECORD_BYTES (MODEL_RECORD_HEADER_BYTES + MODEL_MAX_DATA_BYTES)
#define MODEL_REFUSED_LENGTH_LIMIT 1000U
#define MODEL_REFUSED_BUFFER_BYTES 256U

struct generated_record {
    uint32_t sequence;
    uint64_t timestamp_ms;
    size_t data_length;
    uint8_t data[MODEL_MAX_DATA_BYTES];
};

struct sector_header_classes {
    size_t sequence_one;
    size_t sequence_top;
    size_t magic_version_flags_or_padding;
    size_t sequence_bytes;
    size_t crc_bytes;
};

struct record_classes {
    size_t sequence_one;
    size_t sequence_top;
    size_t timestamp_above_32_bits;
    size_t length_zero;
    size_t length_at_maximum;
    size_t length_inside;
};

struct flip_classes {
    size_t header_bits;
    size_t data_bits;
};

struct length_classes {
    size_t at_bound_plus_one;
    size_t above_bound;
};

static void case_message(char *message, size_t message_bytes, size_t seed_index,
                         unsigned int case_index)
{
    /* The message holds a seed and a case index, which fit its 64 bytes. */
    (void)snprintf(message, message_bytes, "seed %llu, case %u",
                   (unsigned long long)generated_seeds[seed_index], case_index);
}

/* The CRC32C of the definition, one bit at a time, with its initial value and its final XOR. */
static uint32_t model_crc32c(const uint8_t *bytes, size_t length_bytes)
{
    uint32_t crc = 0xFFFFFFFFU;

    for (size_t index = 0U; index < length_bytes; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (crc & 1U) != 0U ? (crc >> 1U) ^ 0x82F63B78U : crc >> 1U;
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

/* Writes the low width_bytes bytes of value into bytes, least significant byte first. */
static void model_store(uint8_t *bytes, uint64_t value, size_t width_bytes)
{
    for (size_t index = 0U; index < width_bytes; ++index) {
        bytes[index] = (uint8_t)((value >> (8U * index)) & 0xFFU);
    }
}

/* Writes the model's sector header: the magic FKS1, version 1, zero flags and padding, the sequence
 * number, and the CRC32C of the first 12 bytes. */
static void model_sector_header(uint8_t *bytes, uint32_t sequence)
{
    const uint8_t magic[4] = {0x46U, 0x4BU, 0x53U, 0x31U};

    memset(bytes, 0, MODEL_SECTOR_HEADER_BYTES);
    memcpy(bytes, magic, sizeof(magic));
    bytes[4] = 0x01U;
    model_store(&bytes[8], sequence, 4U);
    model_store(&bytes[12], model_crc32c(bytes, 12U), 4U);
}

/* Writes the model's record: the sequence number, the timestamp and the data length in
 * little-endian order, the CRC32C of the first 14 bytes and the data, and then the data. */
static void model_record(uint8_t *bytes, const struct generated_record *record)
{
    uint8_t covered[MODEL_RECORD_CRC_OFFSET + MODEL_MAX_DATA_BYTES];

    model_store(&bytes[0], record->sequence, 4U);
    model_store(&bytes[4], record->timestamp_ms, 8U);
    model_store(&bytes[12], (uint64_t)record->data_length, 2U);
    memcpy(covered, bytes, MODEL_RECORD_CRC_OFFSET);
    memcpy(&covered[MODEL_RECORD_CRC_OFFSET], record->data, record->data_length);
    model_store(&bytes[MODEL_RECORD_CRC_OFFSET],
                model_crc32c(covered, MODEL_RECORD_CRC_OFFSET + record->data_length), 4U);
    memcpy(&bytes[MODEL_RECORD_HEADER_BYTES], record->data, record->data_length);
}

/* Draws a sequence number from one of three classes: 1, UINT32_MAX, or any number in between. */
static uint32_t draw_sequence(struct input_generator *generator, unsigned int case_index)
{
    switch (case_index % 3U) {
    case 0U:
        return 1U;
    case 1U:
        return UINT32_MAX;
    default:
        return 1U + (uint32_t)input_generator_below(generator, UINT32_MAX);
    }
}

/* Draws a timestamp from one of three classes: any 64-bit value, a value below 2^32, or a value
 * within 16 of the largest timestamp. */
static uint64_t draw_timestamp(struct input_generator *generator, unsigned int case_index)
{
    switch (case_index % 3U) {
    case 0U:
        return input_generator_next(generator);
    case 1U:
        return input_generator_below(generator, UINT64_C(1) << 32U);
    default:
        return UINT64_MAX - input_generator_below(generator, 16U);
    }
}

/* Draws a data length from one of four classes: 0, the largest length, a length from 1 to 63, or
 * any length from 0 to 64. */
static size_t draw_length(struct input_generator *generator, unsigned int case_index)
{
    switch (case_index % 4U) {
    case 0U:
        return 0U;
    case 1U:
        return MODEL_MAX_DATA_BYTES;
    case 2U:
        return 1U + (size_t)input_generator_below(generator, MODEL_MAX_DATA_BYTES - 1U);
    default:
        return (size_t)input_generator_below(generator, MODEL_MAX_DATA_BYTES + 1U);
    }
}

static void draw_record(struct input_generator *generator, unsigned int case_index,
                        struct generated_record *record)
{
    record->sequence = draw_sequence(generator, case_index);
    record->timestamp_ms = draw_timestamp(generator, case_index);
    record->data_length = draw_length(generator, case_index);
    for (size_t index = 0U; index < record->data_length; ++index) {
        record->data[index] = (uint8_t)input_generator_next(generator);
    }
}

static void count_sector_header_classes(uint32_t sequence, size_t flipped_bit,
                                        struct sector_header_classes *classes)
{
    const size_t flipped_byte = flipped_bit / 8U;

    if (sequence == 1U) {
        classes->sequence_one += 1U;
    }
    if (sequence == UINT32_MAX) {
        classes->sequence_top += 1U;
    }
    if (flipped_byte < 8U) {
        classes->magic_version_flags_or_padding += 1U;
    } else if (flipped_byte < 12U) {
        classes->sequence_bytes += 1U;
    } else {
        classes->crc_bytes += 1U;
    }
}

/* Checks one generated header: its bytes equal the model's, they parse back to its sequence number,
 * and a parse of the model's bytes with one bit changed is refused. */
static void check_sector_header_case(uint32_t sequence, size_t flipped_bit,
                                     struct sector_header_classes *classes, const char *message)
{
    const struct fkv_series_sector_header header = {sequence};
    uint8_t model[MODEL_SECTOR_HEADER_BYTES];
    uint8_t bytes[MODEL_SECTOR_HEADER_BYTES];
    struct fkv_series_sector_header parsed = {0U};

    model_sector_header(model, sequence);
    fkv_series_sector_header_encode(&header, bytes);
    TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(model, bytes, sizeof(bytes), message);
    TEST_ASSERT_TRUE_MESSAGE(fkv_series_sector_header_parse(model, &parsed), message);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(sequence, parsed.sequence, message);
    model[flipped_bit / 8U] ^= (uint8_t)(1U << (flipped_bit % 8U));
    ASSERT_INVARIANT(!fkv_series_sector_header_parse(model, &parsed), message);
    count_sector_header_classes(sequence, flipped_bit, classes);
}

static void count_record_classes(const struct generated_record *record,
                                 struct record_classes *classes)
{
    if (record->sequence == 1U) {
        classes->sequence_one += 1U;
    }
    if (record->sequence == UINT32_MAX) {
        classes->sequence_top += 1U;
    }
    if (record->timestamp_ms > UINT32_MAX) {
        classes->timestamp_above_32_bits += 1U;
    }
    if (record->data_length == 0U) {
        classes->length_zero += 1U;
    } else if (record->data_length == MODEL_MAX_DATA_BYTES) {
        classes->length_at_maximum += 1U;
    } else {
        classes->length_inside += 1U;
    }
}

/* Checks one generated record: the encoding equals the model's bytes, and the parse of those bytes
 * returns the sequence number, the timestamp and the data of the input. */
static void check_record_case(const struct generated_record *record, struct record_classes *classes,
                              const char *message)
{
    const struct fkv_series_record input = {record->sequence, record->timestamp_ms, record->data,
                                            record->data_length};
    uint8_t model[MODEL_LONGEST_RECORD_BYTES];
    uint8_t bytes[MODEL_LONGEST_RECORD_BYTES];
    struct fkv_series_record parsed = {0U, 0U, NULL, 0U};
    const size_t size = MODEL_RECORD_HEADER_BYTES + record->data_length;

    model_record(model, record);
    TEST_ASSERT_EQUAL_MESSAGE(FKV_OK, fkv_series_record_encode(&input, bytes), message);
    TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(model, bytes, size, message);
    TEST_ASSERT_TRUE_MESSAGE(fkv_series_record_parse(bytes, size, &parsed), message);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(record->sequence, parsed.sequence, message);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(record->timestamp_ms, parsed.timestamp_ms, message);
    TEST_ASSERT_EQUAL_MESSAGE(record->data_length, parsed.data_length, message);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, memcmp(record->data, parsed.data, record->data_length),
                                  message);
    count_record_classes(record, classes);
}

/* Checks that a record of the model's bytes parses, and that the parse refuses it once one bit of
 * its bytes is changed. */
static void check_flipped_record(const struct generated_record *record, size_t flipped_bit,
                                 struct flip_classes *classes, const char *message)
{
    uint8_t bytes[MODEL_LONGEST_RECORD_BYTES];
    const size_t size = MODEL_RECORD_HEADER_BYTES + record->data_length;
    const size_t flipped_byte = flipped_bit / 8U;
    struct fkv_series_record parsed = {0U, 0U, NULL, 0U};

    model_record(bytes, record);
    TEST_ASSERT_TRUE_MESSAGE(fkv_series_record_parse(bytes, size, &parsed), message);
    bytes[flipped_byte] ^= (uint8_t)(1U << (flipped_bit % 8U));
    ASSERT_INVARIANT(!fkv_series_record_parse(bytes, size, &parsed), message);
    if (flipped_byte < MODEL_RECORD_HEADER_BYTES) {
        classes->header_bits += 1U;
    } else {
        classes->data_bits += 1U;
    }
}

/* Draws a data length above the largest record: the length one past the bound, or any length up to
 * MODEL_REFUSED_LENGTH_LIMIT. */
static size_t draw_refused_length(struct input_generator *generator, unsigned int case_index)
{
    if (case_index % 2U == 0U) {
        return MODEL_MAX_DATA_BYTES + 1U;
    }
    return MODEL_MAX_DATA_BYTES + 1U +
           (size_t)input_generator_below(generator,
                                         MODEL_REFUSED_LENGTH_LIMIT - MODEL_MAX_DATA_BYTES - 1U);
}

/* Checks that the encoding of a record whose data is data_length bytes is refused, and that the
 * buffer keeps every byte it held before. */
static void check_refused_length(size_t data_length, struct length_classes *classes,
                                 const char *message)
{
    uint8_t data[MODEL_REFUSED_LENGTH_LIMIT] = {0U};
    uint8_t bytes[MODEL_REFUSED_BUFFER_BYTES];
    uint8_t untouched[MODEL_REFUSED_BUFFER_BYTES];
    const struct fkv_series_record record = {1U, 0U, data, data_length};

    memset(bytes, 0xA5, sizeof(bytes));
    memset(untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL_MESSAGE(FKV_INVALID_ARGUMENT, fkv_series_record_encode(&record, bytes),
                              message);
    TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(untouched, bytes, sizeof(bytes), message);
    if (data_length == MODEL_MAX_DATA_BYTES + 1U) {
        classes->at_bound_plus_one += 1U;
    } else {
        classes->above_bound += 1U;
    }
}

/* The sector header of a generated sequence number matches the model, parses back, and is refused
 * with any one of its bits changed. The sequence numbers reach 1, UINT32_MAX and the numbers
 * between, and the changed bits reach the magic, version, flags and padding, the sequence number
 * and the CRC. */
static void test_series_sector_header_matches_the_model_on_generated_sequences(void)
{
    struct sector_header_classes classes = {0U, 0U, 0U, 0U, 0U};

    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {generated_seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < GENERATED_CASES_PER_SEED; ++case_index) {
            char message[64];
            const uint32_t sequence = draw_sequence(&generator, case_index);
            const size_t flipped_bit =
                (size_t)input_generator_below(&generator, (uint64_t)MODEL_SECTOR_HEADER_BYTES * 8U);

            case_message(message, sizeof(message), seed_index, case_index);
            check_sector_header_case(sequence, flipped_bit, &classes, message);
        }
    }
    ASSERT_CLASS_REACHED(classes.sequence_one);
    ASSERT_CLASS_REACHED(classes.sequence_top);
    ASSERT_CLASS_REACHED(classes.magic_version_flags_or_padding);
    ASSERT_CLASS_REACHED(classes.sequence_bytes);
    ASSERT_CLASS_REACHED(classes.crc_bytes);
}

/* A generated record encodes to the model's bytes and parses back to its sequence number, timestamp
 * and data. The data lengths reach 0, 64 and the lengths between, and the timestamps reach values
 * above 2^32. */
static void test_series_record_matches_the_model_on_generated_records(void)
{
    struct record_classes classes = {0U, 0U, 0U, 0U, 0U, 0U};

    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {generated_seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < GENERATED_CASES_PER_SEED; ++case_index) {
            char message[64];
            struct generated_record record = {0U, 0U, 0U, {0U}};

            draw_record(&generator, case_index, &record);
            case_message(message, sizeof(message), seed_index, case_index);
            check_record_case(&record, &classes, message);
        }
    }
    ASSERT_CLASS_REACHED(classes.sequence_one);
    ASSERT_CLASS_REACHED(classes.sequence_top);
    ASSERT_CLASS_REACHED(classes.timestamp_above_32_bits);
    ASSERT_CLASS_REACHED(classes.length_zero);
    ASSERT_CLASS_REACHED(classes.length_at_maximum);
    ASSERT_CLASS_REACHED(classes.length_inside);
}

/* Changing any one bit of a generated record, in its header or in its data, makes the parse refuse
 * it. */
static void test_series_record_refuses_every_single_bit_change_of_a_generated_record(void)
{
    struct flip_classes classes = {0U, 0U};

    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {generated_seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < GENERATED_CASES_PER_SEED; ++case_index) {
            char message[64];
            struct generated_record record = {0U, 0U, 0U, {0U}};
            size_t flipped_bit = 0U;

            draw_record(&generator, case_index, &record);
            flipped_bit = (size_t)input_generator_below(
                &generator, (MODEL_RECORD_HEADER_BYTES + record.data_length) * 8U);
            case_message(message, sizeof(message), seed_index, case_index);
            check_flipped_record(&record, flipped_bit, &classes, message);
        }
    }
    ASSERT_CLASS_REACHED(classes.header_bits);
    ASSERT_CLASS_REACHED(classes.data_bits);
}

/* A record with more than 64 bytes of data is refused, with the buffer left as it was, for lengths
 * just past the bound and for lengths up to 999. */
static void test_series_record_encode_refuses_longer_data_and_writes_nothing(void)
{
    struct length_classes classes = {0U, 0U};

    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {generated_seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < GENERATED_CASES_PER_SEED; ++case_index) {
            char message[64];
            const size_t data_length = draw_refused_length(&generator, case_index);

            case_message(message, sizeof(message), seed_index, case_index);
            check_refused_length(data_length, &classes, message);
        }
    }
    ASSERT_CLASS_REACHED(classes.at_bound_plus_one);
    ASSERT_CLASS_REACHED(classes.above_bound);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_series_sector_header_encodes_the_magic_version_and_sequence_as_literal_bytes);
    RUN_TEST(test_series_sector_header_parses_its_own_encoding);
    RUN_TEST(test_series_sector_header_with_a_damaged_byte_is_refused);
    RUN_TEST(test_series_sector_header_is_erased_only_when_all_its_bytes_are_ones);
    RUN_TEST(test_series_record_encodes_the_timestamp_little_endian_and_its_crc);
    RUN_TEST(test_series_record_at_the_data_bounds_encodes_as_literal_bytes);
    RUN_TEST(test_series_record_with_data_one_byte_past_the_bound_is_refused);
    RUN_TEST(test_series_record_parses_back_what_it_encoded);
    RUN_TEST(test_series_record_with_a_damaged_data_byte_is_refused);
    RUN_TEST(test_series_record_cut_short_of_its_data_is_refused);
    RUN_TEST(test_series_slot_bytes_rounds_the_record_up_to_the_program_unit);
    RUN_TEST(test_series_slots_per_sector_counts_whole_slots_after_the_header);
    RUN_TEST(test_series_slots_per_sector_at_the_bounds_of_one_slot);
    RUN_TEST(test_series_guaranteed_capacity_counts_all_sectors_but_one);
    RUN_TEST(test_series_sector_header_matches_the_model_on_generated_sequences);
    RUN_TEST(test_series_record_matches_the_model_on_generated_records);
    RUN_TEST(test_series_record_refuses_every_single_bit_change_of_a_generated_record);
    RUN_TEST(test_series_record_encode_refuses_longer_data_and_writes_nothing);
    return UNITY_END();
}
