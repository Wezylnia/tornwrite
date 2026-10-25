#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <unity.h>

#include "codec.h"
#include "crc32c.h"
#include "flashkv/config.h"
#include "format.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Sector headers of sequence 1 without the snapshot flag, and of sequence 0x01020304 with it. The
 * CRC bytes were computed outside the engine. */
static const uint8_t plain_sector_header[FKV_SECTOR_HEADER_BYTES] = {
    0x46U, 0x4BU, 0x56U, 0x31U, 0x02U, 0x00U, 0x00U, 0x00U,
    0x01U, 0x00U, 0x00U, 0x00U, 0xF7U, 0x00U, 0x85U, 0xAFU};

static const uint8_t snapshot_sector_header[FKV_SECTOR_HEADER_BYTES] = {
    0x46U, 0x4BU, 0x56U, 0x31U, 0x02U, 0x01U, 0x00U, 0x00U,
    0x04U, 0x03U, 0x02U, 0x01U, 0xEAU, 0xC4U, 0xE1U, 0x5EU};

/* Records with the CRC bytes computed outside the engine. The CRC sits at offset 8 of each record.
 * Key "k" is 0x6B; the value "abc" is 0x61 0x62 0x63; a commit count of 2 is 0x02 0x00 0x00 0x00.
 */
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t count_two[4] = {0x02U, 0x00U, 0x00U, 0x00U};

static const uint8_t put_record_abc[16] = {0x01U, 0x01U, 0x03U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
                                           0xEBU, 0x2CU, 0x80U, 0x22U, 0x6BU, 0x61U, 0x62U, 0x63U};

static const uint8_t put_record_empty_value[13] = {0x01U, 0x01U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U,
                                                   0x00U, 0x39U, 0x94U, 0xB9U, 0xC6U, 0x6BU};

static const uint8_t delete_record_k[13] = {0x02U, 0x01U, 0x00U, 0x00U, 0x02U, 0x00U, 0x00U,
                                            0x00U, 0xE4U, 0x28U, 0x25U, 0x97U, 0x6BU};

static const uint8_t commit_record_count_two[16] = {0x03U, 0x00U, 0x04U, 0x00U, 0x05U, 0x00U,
                                                    0x00U, 0x00U, 0x41U, 0x60U, 0xD9U, 0x8CU,
                                                    0x02U, 0x00U, 0x00U, 0x00U};

static const uint8_t seal_record[12] = {0x04U, 0x00U, 0x00U, 0x00U, 0x05U, 0x00U,
                                        0x00U, 0x00U, 0xACU, 0xABU, 0x52U, 0x0BU};

struct length_case {
    uint8_t type;
    uint8_t key_length;
    uint16_t value_length;
};

/* Recomputes the header CRC after a test changes one field, so that only that field is wrong. */
static void refresh_sector_crc(uint8_t *bytes)
{
    uint32_t running = fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, 12U);

    fkv_store_u32(bytes + 12U, fkv_crc32c_finish(running));
}

static void expect_garbage_with_byte(size_t index, uint8_t value)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    memcpy(bytes, plain_sector_header, sizeof(bytes));
    bytes[index] = value;
    refresh_sector_crc(bytes);
    TEST_ASSERT_EQUAL(FKV_SECTOR_GARBAGE, fkv_sector_header_parse(bytes, &header));
}

/* Writes a record with the given fields and a correct CRC, whatever the lengths. The payload holds
 * the key bytes followed by the value bytes. */
static void craft_record(uint8_t *bytes, uint8_t type, uint8_t key_length, uint16_t value_length,
                         uint32_t transaction, const uint8_t *payload)
{
    size_t payload_bytes = (size_t)key_length + (size_t)value_length;
    uint32_t running;

    bytes[0U] = type;
    bytes[1U] = key_length;
    fkv_store_u16(bytes + 2U, value_length);
    fkv_store_u32(bytes + 4U, transaction);
    memcpy(bytes + FKV_RECORD_HEADER_BYTES, payload, payload_bytes);
    running = fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, 8U);
    running = fkv_crc32c_update(running, bytes + FKV_RECORD_HEADER_BYTES, payload_bytes);
    fkv_store_u32(bytes + 8U, fkv_crc32c_finish(running));
}

static void expect_encoded_record(const struct fkv_record *record, const uint8_t *expected,
                                  size_t length_bytes)
{
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES];

    memset(bytes, 0xA5, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_record_encode(record, bytes));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, bytes, length_bytes);
}

static void test_sector_header_encodes_the_literal_bytes(void)
{
    struct fkv_sector_header header = {1U, false};
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];

    fkv_sector_header_encode(&header, bytes);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(plain_sector_header, bytes, FKV_SECTOR_HEADER_BYTES);
}

static void test_snapshot_header_stores_the_flag_and_the_sequence_little_endian(void)
{
    struct fkv_sector_header header = {UINT32_C(0x01020304), true};
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];

    fkv_sector_header_encode(&header, bytes);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(snapshot_sector_header, bytes, FKV_SECTOR_HEADER_BYTES);
}

static void test_valid_header_parses_to_its_sequence_and_flag(void)
{
    struct fkv_sector_header header = {0U, false};

    TEST_ASSERT_EQUAL(FKV_SECTOR_VALID, fkv_sector_header_parse(snapshot_sector_header, &header));
    TEST_ASSERT_EQUAL_HEX32(UINT32_C(0x01020304), header.sequence);
    TEST_ASSERT_TRUE(header.snapshot);
}

static void test_all_erased_header_is_classified_as_erased(void)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    memset(bytes, 0xFF, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_SECTOR_ERASED, fkv_sector_header_parse(bytes, &header));
}

static void test_header_with_a_wrong_magic_version_padding_or_flag_is_garbage(void)
{
    expect_garbage_with_byte(0U, 0x47U);
    expect_garbage_with_byte(4U, 0x01U);
    expect_garbage_with_byte(6U, 0x01U);
    expect_garbage_with_byte(7U, 0x01U);
    expect_garbage_with_byte(5U, 0x02U);
}

static void test_header_with_a_wrong_crc_is_garbage(void)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    memcpy(bytes, plain_sector_header, sizeof(bytes));
    bytes[12U] ^= 0x01U;
    TEST_ASSERT_EQUAL(FKV_SECTOR_GARBAGE, fkv_sector_header_parse(bytes, &header));
}

static void test_partly_erased_header_is_garbage(void)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    memcpy(bytes, plain_sector_header, sizeof(bytes));
    bytes[0U] = 0xFFU;
    TEST_ASSERT_EQUAL(FKV_SECTOR_GARBAGE, fkv_sector_header_parse(bytes, &header));
}

static void test_put_record_encodes_the_literal_bytes(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_PUT,
        .transaction = 1U,
        .key_length = 1U,
        .value_length = 3U,
        .key = key_k,
        .value = value_abc,
    };

    expect_encoded_record(&record, put_record_abc, sizeof(put_record_abc));
}

static void test_put_record_with_an_empty_value_encodes_the_literal_bytes(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_PUT,
        .transaction = 1U,
        .key_length = 1U,
        .value_length = 0U,
        .key = key_k,
    };

    expect_encoded_record(&record, put_record_empty_value, sizeof(put_record_empty_value));
}

static void test_delete_record_encodes_the_literal_bytes(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_DELETE,
        .transaction = 2U,
        .key_length = 1U,
        .value_length = 0U,
        .key = key_k,
    };

    expect_encoded_record(&record, delete_record_k, sizeof(delete_record_k));
}

static void test_commit_record_encodes_its_count_as_the_value(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_COMMIT,
        .transaction = 5U,
        .key_length = 0U,
        .value_length = 4U,
        .value = count_two,
    };

    expect_encoded_record(&record, commit_record_count_two, sizeof(commit_record_count_two));
}

static void test_seal_record_encodes_the_literal_bytes(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_SEAL,
        .transaction = 5U,
        .key_length = 0U,
        .value_length = 0U,
    };

    expect_encoded_record(&record, seal_record, sizeof(seal_record));
}

static void test_encode_refuses_lengths_that_the_type_does_not_allow(void)
{
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + FKV_MAX_KEY_BYTES];
    struct fkv_record record = {
        .type = FKV_RECORD_DELETE,
        .transaction = 2U,
        .key_length = 1U,
        .value_length = 1U,
        .key = key_k,
        .value = value_abc,
    };

    memset(bytes, 0xA5, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_record_encode(&record, bytes));
    for (size_t index = 0U; index < sizeof(bytes); ++index) {
        TEST_ASSERT_EQUAL_HEX8(0xA5U, bytes[index]);
    }
}

static void test_put_record_parses_back_to_its_fields(void)
{
    struct fkv_record record;

    TEST_ASSERT_EQUAL(FKV_SLOT_VALID,
                      fkv_record_parse(put_record_abc, sizeof(put_record_abc), &record));
    TEST_ASSERT_EQUAL(FKV_RECORD_PUT, record.type);
    TEST_ASSERT_EQUAL_HEX32(1U, record.transaction);
    TEST_ASSERT_EQUAL_UINT8(1U, record.key_length);
    TEST_ASSERT_EQUAL_UINT16(3U, record.value_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(key_k, record.key, 1U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_abc, record.value, 3U);
}

static void test_commit_record_parses_back_to_its_count(void)
{
    struct fkv_record record;

    TEST_ASSERT_EQUAL(FKV_SLOT_VALID, fkv_record_parse(commit_record_count_two,
                                                       sizeof(commit_record_count_two), &record));
    TEST_ASSERT_EQUAL(FKV_RECORD_COMMIT, record.type);
    TEST_ASSERT_EQUAL_HEX32(5U, record.transaction);
    TEST_ASSERT_EQUAL_HEX32(2U, fkv_load_u32(record.value));
}

static void test_slot_is_empty_only_when_its_first_twelve_bytes_are_erased(void)
{
    uint8_t bytes[32];
    struct fkv_record record;

    memset(bytes, 0xFF, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, sizeof(bytes), &record));
    bytes[12U] = 0x00U;
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, sizeof(bytes), &record));
    bytes[12U] = 0xFFU;
    bytes[11U] = 0x01U;
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
}

static void test_slot_shorter_than_a_record_header_is_empty_only_when_erased(void)
{
    uint8_t bytes[5];
    struct fkv_record record;

    memset(bytes, 0xFF, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, sizeof(bytes), &record));
    bytes[4U] = 0x00U;
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
}

static void test_undefined_record_type_is_torn(void)
{
    static const uint8_t undefined_types[] = {0x00U, 0x05U, 0x7FU};
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + 1U];
    struct fkv_record record;

    for (size_t index = 0U; index < sizeof(undefined_types); ++index) {
        craft_record(bytes, undefined_types[index], 1U, 0U, 1U, key_k);
        TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
    }
}

static void test_record_lengths_outside_their_type_limits_are_torn(void)
{
    static const struct length_case refused[] = {
        {FKV_RECORD_PUT, 0U, 0U},
        {FKV_RECORD_PUT, FKV_MAX_KEY_BYTES + 1U, 0U},
        {FKV_RECORD_PUT, 1U, FKV_MAX_VALUE_BYTES + 1U},
        {FKV_RECORD_DELETE, 0U, 0U},
        {FKV_RECORD_DELETE, FKV_MAX_KEY_BYTES + 1U, 0U},
        {FKV_RECORD_DELETE, 1U, 1U},
        {FKV_RECORD_COMMIT, 1U, 4U},
        {FKV_RECORD_COMMIT, 0U, 3U},
        {FKV_RECORD_COMMIT, 0U, 5U},
        {FKV_RECORD_SEAL, 1U, 0U},
        {FKV_RECORD_SEAL, 0U, 1U},
    };
    uint8_t payload[FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES + 1U];
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + sizeof(payload)];
    struct fkv_record record;

    memset(payload, 0, sizeof(payload));
    for (size_t index = 0U; index < sizeof(refused) / sizeof(refused[0]); ++index) {
        size_t length_bytes = FKV_RECORD_HEADER_BYTES + (size_t)refused[index].key_length +
                              (size_t)refused[index].value_length;

        craft_record(bytes, refused[index].type, refused[index].key_length,
                     refused[index].value_length, 1U, payload);
        TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, length_bytes, &record));
    }
}

static void test_record_lengths_at_their_type_limits_are_valid(void)
{
    static const struct length_case accepted[] = {
        {FKV_RECORD_PUT, 1U, 0U},
        {FKV_RECORD_PUT, FKV_MAX_KEY_BYTES, FKV_MAX_VALUE_BYTES},
        {FKV_RECORD_DELETE, FKV_MAX_KEY_BYTES, 0U},
        {FKV_RECORD_COMMIT, 0U, 4U},
        {FKV_RECORD_SEAL, 0U, 0U},
    };
    uint8_t payload[FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES];
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + sizeof(payload)];
    struct fkv_record record;

    memset(payload, 0, sizeof(payload));
    for (size_t index = 0U; index < sizeof(accepted) / sizeof(accepted[0]); ++index) {
        size_t length_bytes =
            fkv_record_size_bytes(accepted[index].key_length, accepted[index].value_length);

        TEST_ASSERT_TRUE(fkv_record_lengths_are_valid(
            accepted[index].type, accepted[index].key_length, accepted[index].value_length));
        craft_record(bytes, accepted[index].type, accepted[index].key_length,
                     accepted[index].value_length, 1U, payload);
        TEST_ASSERT_EQUAL(FKV_SLOT_VALID, fkv_record_parse(bytes, length_bytes, &record));
    }
}

static void test_record_with_any_flipped_byte_is_torn(void)
{
    uint8_t bytes[sizeof(put_record_abc)];
    struct fkv_record record;

    for (size_t index = 0U; index < sizeof(bytes); ++index) {
        memcpy(bytes, put_record_abc, sizeof(bytes));
        bytes[index] ^= 0x01U;
        TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
    }
}

static void test_record_longer_than_the_bytes_left_in_the_sector_is_torn(void)
{
    struct fkv_record record;

    TEST_ASSERT_EQUAL(FKV_SLOT_TORN,
                      fkv_record_parse(put_record_abc, sizeof(put_record_abc) - 1U, &record));
    TEST_ASSERT_EQUAL(FKV_SLOT_VALID,
                      fkv_record_parse(put_record_abc, sizeof(put_record_abc), &record));
}

/* Sequence numbers start at 1, so a header with sequence 0 is garbage even with a matching CRC. */
static void test_header_with_sequence_zero_is_garbage(void)
{
    expect_garbage_with_byte(8U, 0x00U);
}

/* Transaction numbers start at 1, so a record with transaction 0 is torn even with a matching CRC.
 */
static void test_record_with_transaction_zero_is_torn(void)
{
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + 1U];
    struct fkv_record record;

    craft_record(bytes, FKV_RECORD_PUT, 1U, 0U, 0U, key_k);
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
    craft_record(bytes, FKV_RECORD_PUT, 1U, 0U, 1U, key_k);
    TEST_ASSERT_EQUAL(FKV_SLOT_VALID, fkv_record_parse(bytes, sizeof(bytes), &record));
}

/* The number after the largest is the exhausted marker, 0; every other number is followed by the
 * next one. */
static void test_next_number_stops_at_the_largest_number(void)
{
    TEST_ASSERT_EQUAL_UINT32(2U, fkv_next_number(1U));
    TEST_ASSERT_EQUAL_UINT32(1U, fkv_next_number(0U));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, fkv_next_number(UINT32_MAX - 1U));
    TEST_ASSERT_EQUAL_UINT32(0U, fkv_next_number(UINT32_MAX));
}

static void test_round_up_gives_the_next_multiple_of_the_program_unit(void)
{
    static const struct {
        size_t size_bytes;
        size_t unit_bytes;
        size_t expected_bytes;
    } cases[] = {
        {0U, 1U, 0U},   {13U, 1U, 13U},  {13U, 2U, 14U},  {13U, 4U, 16U},  {16U, 4U, 16U},
        {17U, 8U, 24U}, {16U, 16U, 16U}, {17U, 16U, 32U}, {16U, 32U, 32U}, {0U, 32U, 0U},
    };

    for (size_t index = 0U; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        TEST_ASSERT_EQUAL_UINT32(cases[index].expected_bytes,
                                 fkv_round_up(cases[index].size_bytes, cases[index].unit_bytes));
    }
}

/* A size whose next multiple does not fit in size_t gives SIZE_MAX, which no sector holds, instead
 * of a small wrapped size. SIZE_MAX is 3 modulo 4. */
static void test_round_up_gives_size_max_when_the_multiple_does_not_fit(void)
{
    TEST_ASSERT_TRUE(fkv_round_up(SIZE_MAX - 1U, 4U) == SIZE_MAX);
    TEST_ASSERT_TRUE(fkv_round_up(SIZE_MAX, 2U) == SIZE_MAX);
    TEST_ASSERT_TRUE(fkv_round_up(SIZE_MAX - 3U, 4U) == SIZE_MAX - 3U);
}

static void test_record_slot_is_rounded_up_to_each_program_unit(void)
{
    static const size_t units[] = {1U, 2U, 4U, 8U, 16U, 32U};
    static const size_t abc_slots[] = {16U, 16U, 16U, 16U, 16U, 32U};
    static const size_t empty_value_slots[] = {13U, 14U, 16U, 16U, 16U, 32U};

    for (size_t index = 0U; index < sizeof(units) / sizeof(units[0]); ++index) {
        TEST_ASSERT_EQUAL_UINT32(abc_slots[index],
                                 fkv_round_up(fkv_record_size_bytes(1U, 3U), units[index]));
        TEST_ASSERT_EQUAL_UINT32(empty_value_slots[index],
                                 fkv_round_up(fkv_record_size_bytes(1U, 0U), units[index]));
    }
}

/* The extent of a header is the size of the record it describes. A header whose type or lengths are
 * not valid has no extent. */
static void test_extent_of_a_header_is_its_record_size_or_zero_when_invalid(void)
{
    const uint8_t put_header[FKV_RECORD_HEADER_BYTES] = {0x01U, 0x01U, 0x03U, 0x00U, 0x02U, 0x00U,
                                                         0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t commit_header[FKV_RECORD_HEADER_BYTES] = {
        0x03U, 0x00U, 0x04U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t seal_header[FKV_RECORD_HEADER_BYTES] = {0x04U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U,
                                                          0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t unknown_type_header[FKV_RECORD_HEADER_BYTES] = {
        0x09U, 0x01U, 0x03U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t commit_with_key_header[FKV_RECORD_HEADER_BYTES] = {
        0x03U, 0x01U, 0x04U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t erased_header[FKV_RECORD_HEADER_BYTES] = {
        0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};

    TEST_ASSERT_EQUAL(16U, fkv_record_extent_bytes(put_header));
    TEST_ASSERT_EQUAL(16U, fkv_record_extent_bytes(commit_header));
    TEST_ASSERT_EQUAL(12U, fkv_record_extent_bytes(seal_header));
    TEST_ASSERT_EQUAL(0U, fkv_record_extent_bytes(unknown_type_header));
    TEST_ASSERT_EQUAL(0U, fkv_record_extent_bytes(commit_with_key_header));
    TEST_ASSERT_EQUAL(0U, fkv_record_extent_bytes(erased_header));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sector_header_encodes_the_literal_bytes);
    RUN_TEST(test_snapshot_header_stores_the_flag_and_the_sequence_little_endian);
    RUN_TEST(test_valid_header_parses_to_its_sequence_and_flag);
    RUN_TEST(test_all_erased_header_is_classified_as_erased);
    RUN_TEST(test_header_with_a_wrong_magic_version_padding_or_flag_is_garbage);
    RUN_TEST(test_header_with_a_wrong_crc_is_garbage);
    RUN_TEST(test_partly_erased_header_is_garbage);
    RUN_TEST(test_header_with_sequence_zero_is_garbage);
    RUN_TEST(test_put_record_encodes_the_literal_bytes);
    RUN_TEST(test_put_record_with_an_empty_value_encodes_the_literal_bytes);
    RUN_TEST(test_delete_record_encodes_the_literal_bytes);
    RUN_TEST(test_commit_record_encodes_its_count_as_the_value);
    RUN_TEST(test_seal_record_encodes_the_literal_bytes);
    RUN_TEST(test_encode_refuses_lengths_that_the_type_does_not_allow);
    RUN_TEST(test_put_record_parses_back_to_its_fields);
    RUN_TEST(test_commit_record_parses_back_to_its_count);
    RUN_TEST(test_slot_is_empty_only_when_its_first_twelve_bytes_are_erased);
    RUN_TEST(test_slot_shorter_than_a_record_header_is_empty_only_when_erased);
    RUN_TEST(test_undefined_record_type_is_torn);
    RUN_TEST(test_record_lengths_outside_their_type_limits_are_torn);
    RUN_TEST(test_record_lengths_at_their_type_limits_are_valid);
    RUN_TEST(test_record_with_any_flipped_byte_is_torn);
    RUN_TEST(test_record_longer_than_the_bytes_left_in_the_sector_is_torn);
    RUN_TEST(test_record_with_transaction_zero_is_torn);
    RUN_TEST(test_next_number_stops_at_the_largest_number);
    RUN_TEST(test_extent_of_a_header_is_its_record_size_or_zero_when_invalid);
    RUN_TEST(test_round_up_gives_the_next_multiple_of_the_program_unit);
    RUN_TEST(test_round_up_gives_size_max_when_the_multiple_does_not_fit);
    RUN_TEST(test_record_slot_is_rounded_up_to_each_program_unit);
    return UNITY_END();
}
