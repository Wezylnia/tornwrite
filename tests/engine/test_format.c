#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <unity.h>

#include "codec.h"
#include "crc32c.h"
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
    0x46U, 0x4BU, 0x56U, 0x31U, 0x01U, 0x00U, 0x00U, 0x00U,
    0x01U, 0x00U, 0x00U, 0x00U, 0x9EU, 0x87U, 0xC1U, 0x74U};

static const uint8_t snapshot_sector_header[FKV_SECTOR_HEADER_BYTES] = {
    0x46U, 0x4BU, 0x56U, 0x31U, 0x01U, 0x01U, 0x00U, 0x00U,
    0x04U, 0x03U, 0x02U, 0x01U, 0x83U, 0x43U, 0xA5U, 0x85U};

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
    expect_garbage_with_byte(4U, 0x02U);
    expect_garbage_with_byte(6U, 0x01U);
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
    return UNITY_END();
}
