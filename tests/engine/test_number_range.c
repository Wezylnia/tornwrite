#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "engine_fixture.h"

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Keys "j", "k" and "l", one byte each. */
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t key_l[1] = {0x6CU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};

/* Programs a sealed snapshot sector at index 0 of a device of sector_count sectors, with the given
 * sequence number, that puts key k in the given transaction, opens the store and checks key k. The
 * open writes and anchors its own snapshot of key k in sector 1, unless the sequence or the
 * transaction numbers are used up: then it writes nothing. */
static void open_snapshot_on_sectors(struct fkv_store *store, size_t sector_count,
                                     uint32_t sequence, uint32_t transaction)
{
    struct sector_image image;

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, sector_count);
    image_begin(&image, sequence, true);
    image_put(&image, transaction, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, transaction, 1U);
    image_seal(&image, transaction);
    fixture_program_sector(test_device, 0U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, store));
    fixture_expect_value(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

static void open_snapshot_with_numbers(struct fkv_store *store, uint32_t sequence,
                                       uint32_t transaction)
{
    open_snapshot_on_sectors(store, FIXTURE_SECTOR_COUNT, sequence, transaction);
}

/* After a sector with the largest sequence number, no sector can be numbered: the open writes
 * nothing, a put returns NO_SPACE before any flash operation, and the store stays open with its
 * keys. */
static void test_put_after_the_largest_sequence_number_is_refused_without_writing(void)
{
    struct fkv_store store;
    uint64_t before = 0U;

    open_snapshot_with_numbers(&store, UINT32_MAX, 5U);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_NO_SPACE,
                      fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* After a transaction with the largest transaction number, the open writes nothing, and a put
 * returns NO_SPACE before any flash operation. */
static void test_put_after_the_largest_transaction_number_is_refused_without_writing(void)
{
    struct fkv_store store;
    uint64_t before = 0U;

    open_snapshot_with_numbers(&store, 1U, UINT32_MAX);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_NO_SPACE,
                      fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
}

/* With one transaction number left, the open's snapshot takes it, so the put that follows finds no
 * number and returns NO_SPACE before any flash operation. */
static void test_first_write_with_one_transaction_number_left_is_refused_without_writing(void)
{
    struct fkv_store store;
    uint64_t before = 0U;

    open_snapshot_with_numbers(&store, 1U, UINT32_MAX - 1U);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_NO_SPACE,
                      fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
}

/* With two transaction numbers left, the open's snapshot takes UINT32_MAX - 1 and the put of key j
 * UINT32_MAX. The next put is refused. The close needs no number, because its seal carries the last
 * transaction. The reopen reads that transaction back, finds no number left for its snapshot, and
 * opens without writing. */
static void test_the_last_two_transaction_numbers_are_used_before_writes_stop(void)
{
    struct fkv_store store;
    struct fkv_store reopened;

    open_snapshot_with_numbers(&store, 1U, UINT32_MAX - 2U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL(FKV_NO_SPACE,
                      fkv_put(&store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&reopened, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    fixture_expect_absent(&reopened, key_l, sizeof(key_l));
}

/* After a transaction with the largest transaction number, a delete of key k returns NO_SPACE
 * before any flash operation, and key k stays. */
static void test_delete_after_the_largest_transaction_number_is_refused_without_writing(void)
{
    struct fkv_store store;
    uint64_t before = 0U;

    open_snapshot_with_numbers(&store, 1U, UINT32_MAX);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fkv_delete(&store, key_k, sizeof(key_k)));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* After a transaction with the largest transaction number, the commit of a put of key j returns
 * NO_SPACE before any flash operation. The transaction stays open, so the close is refused until it
 * is aborted, and key j stays absent. */
static void test_commit_after_the_largest_transaction_number_keeps_the_transaction_open(void)
{
    struct fkv_store store;
    uint64_t before = 0U;

    open_snapshot_with_numbers(&store, 1U, UINT32_MAX);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_transaction_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_abort(&store));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

/* On five sectors, three of them data sectors, the chain limit is 1. The open writes the snapshot
 * of key k into sector 1, 48 bytes with its header, and 43 puts of key j with 64-byte values end at
 * byte 48 + 43 * 93 = 4047. A put of a 10-byte value takes 39 of the 49 bytes left and leaves 10,
 * fewer than a SEAL's 12. The image's transaction is UINT32_MAX - 45, so the snapshot takes
 * UINT32_MAX - 44 and the last put UINT32_MAX. The close must compact before its seal, the
 * compaction needs a transaction number and none is left, so the close returns NO_SPACE before any
 * flash operation and the store stays open with both keys. */
static void test_close_that_must_compact_without_a_transaction_number_is_refused(void)
{
    static const uint8_t value_ten[10] = {0x31U, 0x31U, 0x31U, 0x31U, 0x31U,
                                          0x31U, 0x31U, 0x31U, 0x31U, 0x31U};
    uint8_t value_long[FKV_MAX_VALUE_BYTES];
    struct fkv_store store;
    uint64_t before = 0U;

    memset(value_long, 0x58, sizeof(value_long));
    open_snapshot_on_sectors(&store, 5U, 1U, UINT32_MAX - 45U);
    for (size_t index = 0U; index < 43U; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_put(&store, key_j, sizeof(key_j), value_long, sizeof(value_long)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_j, sizeof(key_j), value_ten, sizeof(value_ten)));
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fkv_close(&store));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&store, key_j, sizeof(key_j), value_ten, sizeof(value_ten));
}

/* A sector header with sequence 0 is garbage, so a snapshot behind it is never read. */
static void test_open_ignores_a_sector_with_sequence_zero(void)
{
    struct sector_image image;
    struct fkv_store store;

    test_device = fixture_create_device();
    image_begin(&image, 0U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_absent(&store, key_k, sizeof(key_k));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_put_after_the_largest_sequence_number_is_refused_without_writing);
    RUN_TEST(test_put_after_the_largest_transaction_number_is_refused_without_writing);
    RUN_TEST(test_first_write_with_one_transaction_number_left_is_refused_without_writing);
    RUN_TEST(test_the_last_two_transaction_numbers_are_used_before_writes_stop);
    RUN_TEST(test_delete_after_the_largest_transaction_number_is_refused_without_writing);
    RUN_TEST(test_commit_after_the_largest_transaction_number_keeps_the_transaction_open);
    RUN_TEST(test_close_that_must_compact_without_a_transaction_number_is_refused);
    RUN_TEST(test_open_ignores_a_sector_with_sequence_zero);
    return UNITY_END();
}
