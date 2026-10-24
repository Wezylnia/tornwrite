#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "engine_fixture.h"

/* The store at the end of its space: a write that fills the active sector to its last byte, a write
 * one byte longer, and the NO_SPACE status of each writing call when no sector is free. With
 * 4096-byte sectors programmed one byte at a time, the first write of a session puts 32 bytes after
 * the start of its sector: the 16-byte sector header and the 16-byte COMMIT of the empty snapshot.
 * A put of the one-byte key "k" with an n-byte value then takes 12 + 1 + n bytes of PUT and 16
 * bytes of COMMIT, so a 64-byte value takes 93 bytes. A SEAL takes 12 bytes. */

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
static const uint8_t key_j[1] = {0x6AU};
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

/* Fills sector 0 of a formatted store to its last byte: after the 32 bytes of the first write, 43
 * puts of 64-byte values end at byte 32 + 43 * 93 = 4031, and a put of a 36-byte value takes the
 * 65 bytes left. Key k then holds 36 bytes of 0x59. */
static void fill_sector_zero(struct fkv_store *store)
{
    put_values(store, 43U, 0x58U, 64U);
    put_values(store, 1U, 0x59U, 36U);
}

/* Fills both sectors of a formatted two-sector store to their last bytes. Sector 1 takes its
 * 16-byte header, 43 puts of 64-byte values up to byte 16 + 43 * 93 = 4015, and a put of a 52-byte
 * value, which takes the 81 bytes left. Key k then holds 52 bytes of 0x5A. */
static void fill_both_sectors(struct fkv_store *store)
{
    fill_sector_zero(store);
    put_values(store, 43U, 0x58U, 64U);
    put_values(store, 1U, 0x5AU, 52U);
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

/* The put of the 36-byte value needs exactly the 65 bytes left in sector 0, so it stays there: its
 * PUT starts at byte 4031 and its COMMIT of one operation ends at byte 4095. Sector 1 stays erased.
 */
static void test_put_that_ends_at_the_sector_end_stays_in_the_sector(void)
{
    static const uint8_t put_start[4] = {0x01U, 0x01U, 0x24U, 0x00U};
    static const uint8_t commit_start[4] = {0x03U, 0x00U, 0x04U, 0x00U};
    static const uint8_t count_one[4] = {0x01U, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;

    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    fill_sector_zero(&store);
    fixture_expect_flash(test_device, 4031U, put_start, sizeof(put_start));
    fixture_expect_flash(test_device, 4080U, commit_start, sizeof(commit_start));
    fixture_expect_flash(test_device, 4092U, count_one, sizeof(count_one));
    expect_sector_erased(1U);
    expect_key_k_filled(&store, 0x59U, 36U);
}

/* A 37-byte value needs 66 bytes, one more than sector 0 has left, so the put goes to sector 1 with
 * sequence 2, right after its header, and byte 4031 of sector 0 stays erased. */
static void test_put_one_byte_longer_than_the_room_moves_to_the_next_sector(void)
{
    static const uint8_t put_start[4] = {0x01U, 0x01U, 0x25U, 0x00U};
    struct fkv_store store;

    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    put_values(&store, 43U, 0x58U, 64U);
    put_values(&store, 1U, 0x59U, 37U);
    fixture_expect_flash(test_device, 4031U, erased_byte, 1U);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 2U, false);
    fixture_expect_flash(test_device, 4096U + 16U, put_start, sizeof(put_start));
    expect_key_k_filled(&store, 0x59U, 37U);
}

/* A put of a 24-byte value after byte 4031 takes 53 bytes and leaves the 12 bytes of a SEAL, so the
 * close writes the SEAL at byte 4084 of sector 0, and sector 1 stays erased. */
static void test_seal_that_fits_exactly_stays_in_the_active_sector(void)
{
    static const uint8_t seal_start[4] = {0x04U, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;
    struct fkv_store reopened;

    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    put_values(&store, 43U, 0x58U, 64U);
    put_values(&store, 1U, 0x59U, 24U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    fixture_expect_flash(test_device, 4084U, seal_start, sizeof(seal_start));
    expect_sector_erased(1U);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_k_filled(&reopened, 0x59U, 24U);
}

/* A 25-byte value leaves 11 bytes, one fewer than a SEAL needs, so the close writes the SEAL into
 * sector 1 with sequence 2, right after its header. The next open finds the seal and the value. */
static void test_seal_without_room_moves_to_the_next_sector(void)
{
    static const uint8_t seal_start[4] = {0x04U, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;
    struct fkv_store reopened;

    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    put_values(&store, 43U, 0x58U, 64U);
    put_values(&store, 1U, 0x59U, 25U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    fixture_expect_flash(test_device, 4085U, erased_byte, 1U);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 2U, false);
    fixture_expect_flash(test_device, 4096U + 16U, seal_start, sizeof(seal_start));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_k_filled(&reopened, 0x59U, 25U);
}

/* With two sectors, 43 puts of 64-byte values end at byte 4031 of sector 0 and 43 more at byte 4015
 * of sector 1. The 87th put needs 93 bytes and a third sector, so it returns NO_SPACE without a
 * flash operation, and the store stays open with the 86th value. */
static void test_put_reports_no_space_after_86_puts_and_stays_open(void)
{
    struct fkv_store store;
    uint8_t value[FKV_MAX_VALUE_BYTES];
    uint64_t before;

    test_device = fixture_create_formatted_device(2U, &store);
    put_values(&store, 86U, 0x58U, 64U);
    before = fixture_operation_count(test_device);
    memset(value, 0x57, sizeof(value));
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fkv_put(&store, key_k, sizeof(key_k), value, sizeof(value)));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
    expect_key_k_filled(&store, 0x58U, 64U);
}

/* A delete of key k takes 13 bytes of DELETE and 16 of COMMIT, and no sector has room or is free,
 * so it returns NO_SPACE without a flash operation and key k keeps its value. */
static void test_delete_reports_no_space_when_every_sector_is_full(void)
{
    struct fkv_store store;
    uint64_t before;

    test_device = fixture_create_formatted_device(2U, &store);
    fill_both_sectors(&store);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fkv_delete(&store, key_k, sizeof(key_k)));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
    expect_key_k_filled(&store, 0x5AU, 52U);
}

/* The commit of a put of key j returns NO_SPACE without a flash operation. The transaction stays
 * open, so the close is refused until the transaction is aborted, and key j stays absent. */
static void test_commit_reports_no_space_and_keeps_the_transaction_open(void)
{
    static const uint8_t value_j[1] = {0x6AU};
    struct fkv_store store;
    uint64_t before;

    test_device = fixture_create_formatted_device(2U, &store);
    fill_both_sectors(&store);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_transaction_put(&store, key_j, sizeof(key_j), value_j, sizeof(value_j)));
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_abort(&store));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
    expect_key_k_filled(&store, 0x5AU, 52U);
}

/* The SEAL has no room in sector 1 and no sector is free, so the close returns NO_SPACE without a
 * flash operation and the store stays open. The session then has no seal, so an open must write a
 * snapshot, and with no free sector the open returns NO_SPACE too. */
static void test_close_reports_no_space_when_the_seal_has_no_room_and_stays_open(void)
{
    struct fkv_store store;
    struct fkv_store reopened;
    uint64_t before;

    test_device = fixture_create_formatted_device(2U, &store);
    fill_both_sectors(&store);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fkv_close(&store));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
    expect_key_k_filled(&store, 0x5AU, 52U);
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fixture_open(test_device, &reopened));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_put_that_ends_at_the_sector_end_stays_in_the_sector);
    RUN_TEST(test_put_one_byte_longer_than_the_room_moves_to_the_next_sector);
    RUN_TEST(test_seal_that_fits_exactly_stays_in_the_active_sector);
    RUN_TEST(test_seal_without_room_moves_to_the_next_sector);
    RUN_TEST(test_put_reports_no_space_after_86_puts_and_stays_open);
    RUN_TEST(test_delete_reports_no_space_when_every_sector_is_full);
    RUN_TEST(test_commit_reports_no_space_and_keeps_the_transaction_open);
    RUN_TEST(test_close_reports_no_space_when_the_seal_has_no_room_and_stays_open);
    return UNITY_END();
}
