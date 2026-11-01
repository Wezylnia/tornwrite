#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "engine_fixture.h"

/* The active sector at its end: a write that fills it to its last byte, and a write one byte
 * longer, which moves to the next sector. The writes at the chain limit are in test_compaction.c.
 * With 4096-byte sectors programmed one byte at a time, the first write after a format puts 32
 * bytes after the start of its sector: the 16-byte sector header and the 16-byte COMMIT of the
 * empty snapshot. A put of the one-byte key "k" with an n-byte value then takes an operations
 * record of 12 + 4 + 1 + n bytes and a 16-byte COMMIT, so a 64-byte value takes 97 bytes. A SEAL
 * takes 12 bytes. */

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static const uint8_t key_k[1] = {0x6BU};
static const uint8_t erased_byte[1] = {0xFFU};

/* Puts key k count times with a value of value_length bytes of fill, and checks each status. */
static void put_values(struct fkv_store *store, size_t count, uint8_t fill, size_t value_length)
{
    uint8_t value[FKV_MAX_VALUE_BYTES];

    memset(value, fill, sizeof(value));
    for (size_t index = 0U; index < count; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value, value_length));
    }
}

/* Fills sector 0 of a formatted store to its last byte: after the 32 bytes of the first write, 41
 * puts of 64-byte values end at byte 32 + 41 * 97 = 4009, and a put of a 54-byte value takes the
 * 87 bytes left, since 12 + 4 + 1 + 54 + 16 = 87. Key k then holds 54 bytes of 0x59. */
static void fill_sector_zero(struct fkv_store *store)
{
    put_values(store, 41U, 0x58U, 64U);
    put_values(store, 1U, 0x59U, 54U);
}

static void expect_key_k_filled(const struct fkv_store *store, uint8_t fill, size_t value_length)
{
    uint8_t expected[FKV_MAX_VALUE_BYTES];

    memset(expected, fill, sizeof(expected));
    fixture_expect_value(store, key_k, sizeof(key_k), expected, value_length);
}

static void expect_sector_erased(size_t sector)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES] = {0U};
    struct fkv_sector_header header = {0U, false};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, sector * FIXTURE_SECTOR_SIZE_BYTES,
                                                    bytes, sizeof(bytes)));
    TEST_ASSERT_EQUAL(FKV_SECTOR_ERASED, fkv_sector_header_parse(bytes, &header));
}

/* The put of the 54-byte value needs exactly the 87 bytes left in sector 0, so it stays there: its
 * operations record starts at byte 4009 and its COMMIT of one record ends at byte 4095. Sector 1
 * stays erased. */
static void test_put_that_ends_at_the_sector_end_stays_in_the_sector(void)
{
    static const uint8_t put_start[4] = {0x05U, 0x00U, 0x3BU, 0x00U};
    static const uint8_t commit_start[4] = {0x03U, 0x00U, 0x04U, 0x00U};
    static const uint8_t count_one[4] = {0x01U, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;

    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    fill_sector_zero(&store);
    fixture_expect_flash(test_device, 4009U, put_start, sizeof(put_start));
    fixture_expect_flash(test_device, 4080U, commit_start, sizeof(commit_start));
    fixture_expect_flash(test_device, 4092U, count_one, sizeof(count_one));
    expect_sector_erased(1U);
    expect_key_k_filled(&store, 0x59U, 54U);
}

/* A 55-byte value needs 88 bytes, one more than sector 0 has left, so the put goes to sector 1 with
 * sequence 2, right after its header, and byte 4009 of sector 0 stays erased. */
static void test_put_one_byte_longer_than_the_room_moves_to_the_next_sector(void)
{
    static const uint8_t put_start[4] = {0x05U, 0x00U, 0x3CU, 0x00U};
    struct fkv_store store;

    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    put_values(&store, 41U, 0x58U, 64U);
    put_values(&store, 1U, 0x59U, 55U);
    fixture_expect_flash(test_device, 4009U, erased_byte, 1U);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 2U, false);
    fixture_expect_flash(test_device, 4096U + 16U, put_start, sizeof(put_start));
    expect_key_k_filled(&store, 0x59U, 55U);
}

/* A put of a 42-byte value takes 75 bytes and leaves the 12 bytes of a SEAL, so the close writes
 * the SEAL at byte 4084 of sector 0, and sector 1 stays erased. */
static void test_seal_that_fits_exactly_stays_in_the_active_sector(void)
{
    static const uint8_t seal_start[4] = {0x04U, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;
    struct fkv_store reopened;

    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    put_values(&store, 41U, 0x58U, 64U);
    put_values(&store, 1U, 0x59U, 42U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    fixture_expect_flash(test_device, 4084U, seal_start, sizeof(seal_start));
    expect_sector_erased(1U);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_k_filled(&reopened, 0x59U, 42U);
}

/* A 43-byte value takes 76 bytes and leaves 11, one fewer than a SEAL needs, so the close writes
 * the SEAL into sector 1 with sequence 2, right after its header. The next open finds the seal and
 * the value. */
static void test_seal_without_room_moves_to_the_next_sector(void)
{
    static const uint8_t seal_start[4] = {0x04U, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;
    struct fkv_store reopened;

    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    put_values(&store, 41U, 0x58U, 64U);
    put_values(&store, 1U, 0x59U, 43U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    fixture_expect_flash(test_device, 4085U, erased_byte, 1U);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 2U, false);
    fixture_expect_flash(test_device, 4096U + 16U, seal_start, sizeof(seal_start));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_k_filled(&reopened, 0x59U, 43U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_put_that_ends_at_the_sector_end_stays_in_the_sector);
    RUN_TEST(test_put_one_byte_longer_than_the_room_moves_to_the_next_sector);
    RUN_TEST(test_seal_that_fits_exactly_stays_in_the_active_sector);
    RUN_TEST(test_seal_without_room_moves_to_the_next_sector);
    return UNITY_END();
}
