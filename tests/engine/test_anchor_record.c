#include <stddef.h>
#include <stdint.h>

#include <unity.h>

#include "anchor.h"
#include "format.h"

/* The anchor record of format v2 is 12 bytes: the snapshot's sequence number, its data sector
 * index, both little-endian u32, and the CRC32C of those eight bytes. The expected checksums below
 * come from an independent CRC32C implementation (reflected polynomial 0x82F63B78, initial and
 * final value 0xFFFFFFFF), so each literal record is the byte layout that the format defines. */

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_anchor_encode_writes_the_initial_anchor_bytes(void)
{
    const struct fkv_anchor anchor = {.sequence = 0U, .sector_index = 0U};
    const uint8_t expected[FKV_ANCHOR_RECORD_BYTES] = {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                       0x00U, 0x00U, 0x8AU, 0xB2U, 0x28U, 0x8CU};
    uint8_t bytes[FKV_ANCHOR_RECORD_BYTES] = {0U};

    fkv_anchor_encode(&anchor, bytes);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, bytes, FKV_ANCHOR_RECORD_BYTES);
}

static void test_anchor_encode_writes_sequence_and_sector_little_endian(void)
{
    const struct fkv_anchor anchor = {.sequence = 0x01020304U, .sector_index = 0x0A0B0C0DU};
    const uint8_t expected[FKV_ANCHOR_RECORD_BYTES] = {0x04U, 0x03U, 0x02U, 0x01U, 0x0DU, 0x0CU,
                                                       0x0BU, 0x0AU, 0xBBU, 0xABU, 0x10U, 0xC2U};
    uint8_t bytes[FKV_ANCHOR_RECORD_BYTES] = {0U};

    fkv_anchor_encode(&anchor, bytes);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, bytes, FKV_ANCHOR_RECORD_BYTES);
}

static void test_anchor_parse_erased_slot_is_empty(void)
{
    uint8_t bytes[FKV_ANCHOR_RECORD_BYTES];
    struct fkv_anchor anchor = {0U, 0U};

    for (size_t index = 0U; index < FKV_ANCHOR_RECORD_BYTES; ++index) {
        bytes[index] = FKV_ERASED_BYTE;
    }
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_anchor_parse(bytes, 62U, &anchor));
}

static void test_anchor_parse_reads_back_the_encoded_anchor(void)
{
    const uint8_t record[FKV_ANCHOR_RECORD_BYTES] = {0x04U, 0x03U, 0x02U, 0x01U, 0x09U, 0x00U,
                                                     0x00U, 0x00U, 0x8EU, 0x43U, 0xACU, 0xDDU};
    struct fkv_anchor anchor = {0U, 0U};

    TEST_ASSERT_EQUAL(FKV_SLOT_VALID, fkv_anchor_parse(record, 62U, &anchor));
    TEST_ASSERT_EQUAL_UINT32(0x01020304U, anchor.sequence);
    TEST_ASSERT_EQUAL_UINT32(9U, anchor.sector_index);
}

static void test_anchor_parse_accepts_the_first_data_sector(void)
{
    const uint8_t record[FKV_ANCHOR_RECORD_BYTES] = {0x01U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                     0x00U, 0x00U, 0xADU, 0xCFU, 0x14U, 0xC5U};
    struct fkv_anchor anchor = {0U, 0U};

    TEST_ASSERT_EQUAL(FKV_SLOT_VALID, fkv_anchor_parse(record, 62U, &anchor));
    TEST_ASSERT_EQUAL_UINT32(1U, anchor.sequence);
    TEST_ASSERT_EQUAL_UINT32(0U, anchor.sector_index);
}

static void test_anchor_parse_accepts_the_last_data_sector(void)
{
    const uint8_t record[FKV_ANCHOR_RECORD_BYTES] = {0x04U, 0x03U, 0x02U, 0x01U, 0x3DU, 0x00U,
                                                     0x00U, 0x00U, 0xCBU, 0xD7U, 0xCFU, 0x98U};
    struct fkv_anchor anchor = {0U, 0U};

    TEST_ASSERT_EQUAL(FKV_SLOT_VALID, fkv_anchor_parse(record, 62U, &anchor));
    TEST_ASSERT_EQUAL_UINT32(61U, anchor.sector_index);
}

static void test_anchor_parse_rejects_a_sector_past_the_data_pool(void)
{
    const uint8_t record[FKV_ANCHOR_RECORD_BYTES] = {0x04U, 0x03U, 0x02U, 0x01U, 0x3DU, 0x00U,
                                                     0x00U, 0x00U, 0xCBU, 0xD7U, 0xCFU, 0x98U};
    struct fkv_anchor anchor = {0U, 0U};

    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_anchor_parse(record, 61U, &anchor));
}

static void test_anchor_parse_accepts_the_largest_sequence_number(void)
{
    const uint8_t record[FKV_ANCHOR_RECORD_BYTES] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x01U, 0x00U,
                                                     0x00U, 0x00U, 0x47U, 0x55U, 0xBAU, 0x22U};
    struct fkv_anchor anchor = {0U, 0U};

    TEST_ASSERT_EQUAL(FKV_SLOT_VALID, fkv_anchor_parse(record, 62U, &anchor));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, anchor.sequence);
}

static void test_anchor_parse_rejects_a_flipped_checksum_bit(void)
{
    uint8_t record[FKV_ANCHOR_RECORD_BYTES] = {0x04U, 0x03U, 0x02U, 0x01U, 0x09U, 0x00U,
                                               0x00U, 0x00U, 0x8EU, 0x43U, 0xACU, 0xDDU};
    struct fkv_anchor anchor = {0U, 0U};

    record[8] ^= 0x01U;
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_anchor_parse(record, 62U, &anchor));
}

static void test_anchor_parse_rejects_a_flipped_sequence_bit(void)
{
    uint8_t record[FKV_ANCHOR_RECORD_BYTES] = {0x04U, 0x03U, 0x02U, 0x01U, 0x09U, 0x00U,
                                               0x00U, 0x00U, 0x8EU, 0x43U, 0xACU, 0xDDU};
    struct fkv_anchor anchor = {0U, 0U};

    record[0] ^= 0x80U;
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_anchor_parse(record, 62U, &anchor));
}

static void test_anchor_parse_rejects_a_partly_erased_slot(void)
{
    uint8_t record[FKV_ANCHOR_RECORD_BYTES] = {0x04U, 0x03U, 0x02U, 0x01U, 0x09U, 0x00U,
                                               0x00U, 0x00U, 0x8EU, 0x43U, 0xACU, 0xDDU};
    struct fkv_anchor anchor = {0U, 0U};

    for (size_t index = 0U; index < 4U; ++index) {
        record[index] = FKV_ERASED_BYTE;
    }
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_anchor_parse(record, 62U, &anchor));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_anchor_encode_writes_the_initial_anchor_bytes);
    RUN_TEST(test_anchor_encode_writes_sequence_and_sector_little_endian);
    RUN_TEST(test_anchor_parse_erased_slot_is_empty);
    RUN_TEST(test_anchor_parse_reads_back_the_encoded_anchor);
    RUN_TEST(test_anchor_parse_accepts_the_first_data_sector);
    RUN_TEST(test_anchor_parse_accepts_the_last_data_sector);
    RUN_TEST(test_anchor_parse_rejects_a_sector_past_the_data_pool);
    RUN_TEST(test_anchor_parse_accepts_the_largest_sequence_number);
    RUN_TEST(test_anchor_parse_rejects_a_flipped_checksum_bit);
    RUN_TEST(test_anchor_parse_rejects_a_flipped_sequence_bit);
    RUN_TEST(test_anchor_parse_rejects_a_partly_erased_slot);
    return UNITY_END();
}
