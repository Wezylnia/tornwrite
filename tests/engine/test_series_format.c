#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <unity.h>

#include "flashkv/status.h"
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
    return UNITY_END();
}
