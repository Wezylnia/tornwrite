#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <unity.h>

#include "flashkv/config.h"
#include "format.h"
#include "inexact_assertions.h"
#include "input_generator.h"

/* The disk format functions checked against a model of docs/disk-format.md written in this file:
 * its field offsets, its little-endian numbers, its bitwise CRC32C and its length limits. The
 * literal byte tests are in test_format.c. */

void setUp(void)
{
}

void tearDown(void)
{
}

static const uint64_t seeds[] = {UINT64_C(0x4), UINT64_C(0xF0A3A7), UINT64_C(0xD15C0)};
#define SEED_COUNT (sizeof(seeds) / sizeof(seeds[0]))

/* The longest record: its header and the largest payload. */
#define LONGEST_RECORD_BYTES FKV_MAX_RECORD_BYTES

static void case_message(char *message, size_t message_bytes, size_t seed_index,
                         unsigned int case_index)
{
    /* The message holds a seed and a case index, which fit its 64 bytes, so the length that
     * snprintf returns is not checked. */
    (void)snprintf(message, message_bytes, "seed %llu, case %u",
                   (unsigned long long)seeds[seed_index], case_index);
}

static void model_store_u16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value & 0xFFU);
    bytes[1] = (uint8_t)(value >> 8U);
}

static void model_store_u32(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)(value & 0xFFU);
    bytes[1] = (uint8_t)((value >> 8U) & 0xFFU);
    bytes[2] = (uint8_t)((value >> 16U) & 0xFFU);
    bytes[3] = (uint8_t)(value >> 24U);
}

/* The running CRC32C of the definition, one bit at a time, before its final XOR. */
static uint32_t model_crc_update(uint32_t crc, const uint8_t *bytes, size_t length_bytes)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (crc & 1U) != 0U ? (crc >> 1U) ^ 0x82F63B78U : crc >> 1U;
        }
    }
    return crc;
}

/* Draws a number of 1 to UINT32_MAX from one of three ranges in turn: the four smallest numbers,
 * the four largest numbers, and the whole range. */
static uint32_t draw_number(struct input_generator *generator, unsigned int case_index)
{
    switch (case_index % 3U) {
    case 0U:
        return 1U + (uint32_t)input_generator_below(generator, 4U);
    case 1U:
        return UINT32_MAX - (uint32_t)input_generator_below(generator, 4U);
    default:
        return 1U + (uint32_t)input_generator_below(generator, UINT32_MAX);
    }
}

/* Checks that header encodes to the model's bytes and parses back to its fields, and that the bytes
 * with flipped_bit changed parse as garbage. */
static void expect_header_matches_the_model(const struct fkv_sector_header *header,
                                            size_t flipped_bit, const char *message)
{
    uint8_t model[FKV_SECTOR_HEADER_BYTES] = {0x46U, 0x4BU, 0x56U, 0x31U, 0x03U};
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header parsed = {0U, false};

    model[5] = (uint8_t)(header->snapshot ? 0x01U : 0x00U);
    model_store_u32(&model[8], header->sequence);
    model_store_u32(&model[12], model_crc_update(0xFFFFFFFFU, model, 12U) ^ 0xFFFFFFFFU);
    fkv_sector_header_encode(header, bytes);
    TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(model, bytes, sizeof(bytes), message);
    TEST_ASSERT_EQUAL_MESSAGE(FKV_SECTOR_VALID, fkv_sector_header_parse(bytes, &parsed), message);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(header->sequence, parsed.sequence, message);
    TEST_ASSERT_EQUAL_MESSAGE(header->snapshot, parsed.snapshot, message);
    bytes[flipped_bit / 8U] ^= (uint8_t)(1U << (flipped_bit % 8U));
    TEST_ASSERT_EQUAL_MESSAGE(FKV_SECTOR_GARBAGE, fkv_sector_header_parse(bytes, &parsed), message);
}

/* A header must hold the model's bytes, parse back to its fields, and stop parsing as valid when
 * any one bit of it changes: a CRC32C detects every error burst of up to 32 bits. The headers must
 * reach both flag values, sequence 1, sequence UINT32_MAX and a sequence above 2^24 - 1. */
static void test_sector_header_matches_the_model_on_generated_headers(void)
{
    size_t snapshots = 0U;
    size_t plain_headers = 0U;
    size_t first_sequences = 0U;
    size_t largest_sequences = 0U;
    size_t high_byte_sequences = 0U;

    for (size_t seed_index = 0U; seed_index < SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < 300U; ++case_index) {
            char message[64];
            struct fkv_sector_header header = {0U, false};
            size_t flipped_bit;

            header.sequence = draw_number(&generator, case_index);
            header.snapshot = input_generator_below(&generator, 2U) == 1U;
            flipped_bit = (size_t)input_generator_below(&generator, 128U);
            snapshots += header.snapshot ? 1U : 0U;
            plain_headers += header.snapshot ? 0U : 1U;
            first_sequences += header.sequence == 1U ? 1U : 0U;
            largest_sequences += header.sequence == UINT32_MAX ? 1U : 0U;
            high_byte_sequences += header.sequence > 16777215U ? 1U : 0U;
            case_message(message, sizeof(message), seed_index, case_index);
            expect_header_matches_the_model(&header, flipped_bit, message);
        }
    }
    ASSERT_CLASS_REACHED(snapshots);
    ASSERT_CLASS_REACHED(plain_headers);
    ASSERT_CLASS_REACHED(first_sequences);
    ASSERT_CLASS_REACHED(largest_sequences);
    ASSERT_CLASS_REACHED(high_byte_sequences);
}

/* The classes that the generated entries and records reach. */
struct entry_counts {
    size_t deletes;
    size_t longest_keys;
    size_t longest_values;
    size_t empty_put_values;
};

/* Writes one entry to payload and returns its size: a put or a delete, with a key and a value
 * within the limits of docs/disk-format.md. longest makes a put of the largest key and value. */
static size_t draw_entry(struct input_generator *generator, bool longest, uint8_t *payload,
                         struct entry_counts *counts)
{
    const bool is_delete = !longest && input_generator_below(generator, 2U) == 1U;
    const uint8_t key_length =
        longest ? (uint8_t)FKV_MAX_KEY_BYTES
                : (uint8_t)(1U + input_generator_below(generator, FKV_MAX_KEY_BYTES));
    uint16_t value_length = 0U;

    if (!is_delete) {
        value_length = longest
                           ? (uint16_t)FKV_MAX_VALUE_BYTES
                           : (uint16_t)input_generator_below(generator, FKV_MAX_VALUE_BYTES + 1U);
    }
    const size_t size_bytes = (size_t)FKV_ENTRY_HEADER_BYTES + key_length + value_length;

    payload[0] = is_delete ? 0x02U : 0x01U;
    payload[1] = key_length;
    model_store_u16(&payload[2], value_length);
    for (size_t index = 4U; index < size_bytes; ++index) {
        payload[index] = (uint8_t)input_generator_next(generator);
    }
    counts->deletes += is_delete ? 1U : 0U;
    counts->longest_keys += key_length == FKV_MAX_KEY_BYTES ? 1U : 0U;
    counts->longest_values += !is_delete && value_length == FKV_MAX_VALUE_BYTES ? 1U : 0U;
    counts->empty_put_values += !is_delete && value_length == 0U ? 1U : 0U;
    return size_bytes;
}

/* Draws a record of a type that the format defines, with its payload in payload. An operations
 * record holds one to FKV_MAX_TRANSACTION_OPERATIONS entries; every fifth case holds that many of
 * the largest puts, so that the largest payload is reached. */
static struct fkv_record draw_record(struct input_generator *generator, unsigned int case_index,
                                     uint8_t *payload, struct entry_counts *counts)
{
    static const uint8_t types[3] = {FKV_RECORD_OPERATIONS, FKV_RECORD_COMMIT, FKV_RECORD_SEAL};
    const bool longest = case_index % 5U == 0U;
    struct fkv_record record = {.key_length = 0U, .value_length = 0U};
    size_t payload_bytes = 0U;

    record.type = types[input_generator_below(generator, 3U)];
    record.transaction = draw_number(generator, case_index);
    if (record.type == FKV_RECORD_OPERATIONS) {
        const size_t entry_count =
            longest ? FKV_MAX_TRANSACTION_OPERATIONS
                    : 1U + (size_t)input_generator_below(generator, FKV_MAX_TRANSACTION_OPERATIONS);

        for (size_t entry = 0U; entry < entry_count; ++entry) {
            payload_bytes += draw_entry(generator, longest, &payload[payload_bytes], counts);
        }
    }
    if (record.type == FKV_RECORD_COMMIT) {
        payload_bytes = FKV_COMMIT_VALUE_BYTES;
        for (size_t index = 0U; index < payload_bytes; ++index) {
            payload[index] = (uint8_t)input_generator_next(generator);
        }
    }
    record.value_length = (uint16_t)payload_bytes;
    record.key = payload;
    record.value = payload;
    return record;
}

static size_t type_index(uint8_t type)
{
    switch (type) {
    case FKV_RECORD_OPERATIONS:
        return 0U;
    case FKV_RECORD_COMMIT:
        return 1U;
    default:
        return 2U;
    }
}

/* Writes the bytes of record as docs/disk-format.md defines them and returns their count. */
static size_t model_record(const struct fkv_record *record, uint8_t *model)
{
    const size_t payload_bytes = (size_t)record->key_length + record->value_length;
    uint32_t crc;

    model[0] = record->type;
    model[1] = record->key_length;
    model_store_u16(&model[2], record->value_length);
    model_store_u32(&model[4], record->transaction);
    memcpy(&model[12], record->key, payload_bytes);
    crc = model_crc_update(0xFFFFFFFFU, model, 8U);
    crc = model_crc_update(crc, &model[12], payload_bytes);
    model_store_u32(&model[8], crc ^ 0xFFFFFFFFU);
    return 12U + payload_bytes;
}

/* Checks that bytes parse back to the fields of record, with the key and value in place. */
static void expect_record_parses_back(const uint8_t *bytes, size_t size_bytes,
                                      const struct fkv_record *record, const char *message)
{
    struct fkv_record parsed;

    memset(&parsed, 0, sizeof(parsed));
    TEST_ASSERT_EQUAL_MESSAGE(FKV_SLOT_VALID, fkv_record_parse(bytes, size_bytes, &parsed),
                              message);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(record->type, parsed.type, message);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(record->key_length, parsed.key_length, message);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(record->value_length, parsed.value_length, message);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(record->transaction, parsed.transaction, message);
    TEST_ASSERT_TRUE_MESSAGE(parsed.key == &bytes[12], message);
    TEST_ASSERT_TRUE_MESSAGE(parsed.value == &bytes[12U + record->key_length], message);
}

/* A record must hold the model's bytes and parse back to its fields. Its size and the extent of its
 * header are 12 bytes plus its payload, and with one byte fewer left in the sector it is torn. The
 * records must reach each type, a payload of the largest size, a 16-byte key, a 64-byte value, an
 * empty put value, a delete and a transaction number above 2^24 - 1. */
static void test_record_matches_the_model_on_generated_records(void)
{
    size_t type_counts[3] = {0U, 0U, 0U};
    size_t high_byte_transactions = 0U;
    struct entry_counts counts = {0U, 0U, 0U, 0U};

    for (size_t seed_index = 0U; seed_index < SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < 300U; ++case_index) {
            char message[64];
            uint8_t payload[LONGEST_RECORD_BYTES];
            uint8_t model[LONGEST_RECORD_BYTES];
            uint8_t bytes[LONGEST_RECORD_BYTES];
            struct fkv_record parsed;
            const struct fkv_record record = draw_record(&generator, case_index, payload, &counts);
            const size_t size_bytes = model_record(&record, model);

            type_counts[type_index(record.type)] += 1U;
            high_byte_transactions += record.transaction > 16777215U ? 1U : 0U;
            case_message(message, sizeof(message), seed_index, case_index);
            memset(bytes, 0xA5, sizeof(bytes));
            TEST_ASSERT_EQUAL_MESSAGE(FKV_OK, fkv_record_encode(&record, bytes), message);
            TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(model, bytes, size_bytes, message);
            TEST_ASSERT_EQUAL_MESSAGE(
                size_bytes, fkv_record_size_bytes(record.key_length, record.value_length), message);
            TEST_ASSERT_EQUAL_MESSAGE(size_bytes, fkv_record_extent_bytes(bytes), message);
            expect_record_parses_back(bytes, size_bytes, &record, message);
            TEST_ASSERT_EQUAL_MESSAGE(FKV_SLOT_TORN,
                                      fkv_record_parse(bytes, size_bytes - 1U, &parsed), message);
        }
    }
    for (size_t type = 0U; type < 3U; ++type) {
        ASSERT_CLASS_REACHED(type_counts[type]);
    }
    ASSERT_CLASS_REACHED(counts.deletes);
    ASSERT_CLASS_REACHED(counts.longest_keys);
    ASSERT_CLASS_REACHED(counts.longest_values);
    ASSERT_CLASS_REACHED(counts.empty_put_values);
    ASSERT_CLASS_REACHED(high_byte_transactions);
}

/* The length limits of each record type in the table of docs/disk-format.md. The payload of an
 * operations record is checked by its entries, which the record tests of test_format.c cover. */
static bool model_lengths_are_valid(uint8_t type, uint8_t key_length, uint16_t value_length)
{
    switch (type) {
    case 0x05U:
        return key_length == 0U && value_length >= 5U && value_length <= 672U;
    case 0x03U:
        return key_length == 0U && value_length == 4U;
    case 0x04U:
        return key_length == 0U && value_length == 0U;
    default:
        return false;
    }
}

/* Every type code from 0 to 5 and 0xFF, every key length from 0 to 17 and every value length from
 * 0 to 65, and 0xFFFF, must be classified as the model classifies it. */
static void test_record_lengths_match_the_model_at_every_length_near_the_limits(void)
{
    static const uint8_t types[7] = {0x00U, 0x01U, 0x02U, 0x03U, 0x04U, 0x05U, 0xFFU};
    size_t valid_cases = 0U;

    for (size_t type_slot = 0U; type_slot < sizeof(types); ++type_slot) {
        for (uint8_t key_length = 0U; key_length <= 17U; ++key_length) {
            for (uint32_t value_length = 0U; value_length <= 66U; ++value_length) {
                const uint16_t value = value_length == 66U ? UINT16_MAX : (uint16_t)value_length;
                const bool expected = model_lengths_are_valid(types[type_slot], key_length, value);
                char message[64];

                valid_cases += expected ? 1U : 0U;
                /* The message holds three small numbers, which fit its 64 bytes, so the length
                 * that snprintf returns is not checked. */
                (void)snprintf(message, sizeof(message), "type %u, key %u, value %u",
                               (unsigned int)types[type_slot], (unsigned int)key_length,
                               (unsigned int)value);
                TEST_ASSERT_EQUAL_MESSAGE(
                    expected, fkv_record_lengths_are_valid(types[type_slot], key_length, value),
                    message);
            }
        }
    }
    /* OPERATIONS: no key and a payload of 5 to 65 bytes, 61 lengths, since 66 is passed as
     * UINT16_MAX; COMMIT and SEAL: one each. */
    TEST_ASSERT_EQUAL_UINT(63U, valid_cases);
}

/* The number after each number is the next one, and after UINT32_MAX the exhausted marker 0. The
 * numbers must reach UINT32_MAX and a number below 256. */
static void test_next_number_matches_the_model_on_generated_numbers(void)
{
    size_t largest_numbers = 0U;
    size_t small_numbers = 0U;

    for (size_t seed_index = 0U; seed_index < SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < 300U; ++case_index) {
            char message[64];
            const uint32_t number = draw_number(&generator, case_index);
            const uint32_t expected = number == 0xFFFFFFFFU ? 0U : number + 1U;

            largest_numbers += number == UINT32_MAX ? 1U : 0U;
            small_numbers += number < 256U ? 1U : 0U;
            case_message(message, sizeof(message), seed_index, case_index);
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(expected, fkv_next_number(number), message);
        }
    }
    ASSERT_CLASS_REACHED(largest_numbers);
    ASSERT_CLASS_REACHED(small_numbers);
}

/* The next multiple of unit at or above size, computed by division; SIZE_MAX when that multiple
 * does not fit in size_t. */
static size_t model_round_up(size_t size_bytes, size_t unit_bytes)
{
    const size_t quotient = size_bytes / unit_bytes;

    if (quotient * unit_bytes == size_bytes) {
        return size_bytes;
    }
    if (quotient + 1U > SIZE_MAX / unit_bytes) {
        return SIZE_MAX;
    }
    return (quotient + 1U) * unit_bytes;
}

/* Each program unit that the engine accepts rounds sizes drawn from three ranges in turn: below
 * 4096, within 64 of SIZE_MAX, and the whole range. The sizes must reach a multiple of the unit, a
 * size that rounds up, and a size whose multiple does not fit. */
static void test_round_up_matches_the_model_on_generated_sizes(void)
{
    static const size_t units[6] = {1U, 2U, 4U, 8U, 16U, 32U};
    size_t multiples = 0U;
    size_t rounded = 0U;
    size_t saturated = 0U;

    for (size_t seed_index = 0U; seed_index < SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < 300U; ++case_index) {
            char message[64];
            const size_t unit = units[input_generator_below(&generator, 6U)];
            size_t size = (size_t)input_generator_next(&generator);
            size_t expected;

            if (case_index % 3U == 0U) {
                size = (size_t)input_generator_below(&generator, 4096U);
            } else if (case_index % 3U == 1U) {
                size = SIZE_MAX - (size_t)input_generator_below(&generator, 64U);
            }
            expected = model_round_up(size, unit);
            multiples += expected == size ? 1U : 0U;
            rounded += expected != size && expected != SIZE_MAX ? 1U : 0U;
            saturated += expected == SIZE_MAX && size % unit != 0U ? 1U : 0U;
            case_message(message, sizeof(message), seed_index, case_index);
            TEST_ASSERT_EQUAL_UINT64_MESSAGE((uint64_t)expected, (uint64_t)fkv_round_up(size, unit),
                                             message);
        }
    }
    ASSERT_CLASS_REACHED(multiples);
    ASSERT_CLASS_REACHED(rounded);
    ASSERT_CLASS_REACHED(saturated);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sector_header_matches_the_model_on_generated_headers);
    RUN_TEST(test_record_matches_the_model_on_generated_records);
    RUN_TEST(test_record_lengths_match_the_model_at_every_length_near_the_limits);
    RUN_TEST(test_next_number_matches_the_model_on_generated_numbers);
    RUN_TEST(test_round_up_matches_the_model_on_generated_sizes);
    return UNITY_END();
}
