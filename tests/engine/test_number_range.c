#include <stddef.h>
#include <stdint.h>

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

/* Programs a sealed snapshot sector at index 0 with the given sequence number that puts key k in
 * the given transaction, opens the store and checks key k. The seal ends the session, so the open
 * writes nothing. */
static void open_snapshot_with_numbers(struct fkv_store *store, uint32_t sequence,
                                       uint32_t transaction)
{
    struct sector_image image;

    test_device = fixture_create_device();
    image_begin(&image, sequence, true);
    image_put(&image, transaction, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, transaction, 1U);
    image_seal(&image, transaction);
    fixture_program_sector(test_device, 0U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, store));
    fixture_expect_value(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* After a sector with the largest sequence number, no sector can be numbered: a put returns
 * NO_SPACE before any flash operation, and the store stays open with its keys. */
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

/* After a transaction with the largest transaction number, a put returns NO_SPACE before any flash
 * operation. */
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

/* The first write of a session needs two transaction numbers, one for its snapshot and one for the
 * put. With one number left the put returns NO_SPACE before any flash operation. */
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

/* With two transaction numbers left, the first write of the session takes them both: its snapshot
 * is transaction UINT32_MAX - 1 and its put UINT32_MAX. The next put is refused. The close needs no
 * number, because its seal carries the last transaction, and an open reads that transaction back.
 */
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
    RUN_TEST(test_open_ignores_a_sector_with_sequence_zero);
    return UNITY_END();
}
