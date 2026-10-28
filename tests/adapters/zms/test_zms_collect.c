/* The explicit collection of the ZMS adapter: zms_sector_use_next. It closes the active sector,
 * writing a junk entry into every unused entry slot and then the close entry, moves to the next
 * sector, and collects the sector after that: when that sector is closed, its live entries are
 * copied into the new active sector; the collected sector is erased in either case, with a fresh
 * empty entry. A sector that has never been used is erased and given an empty entry when it
 * becomes the active one. The call is a sector switch that collects, and it erases on every call.
 *
 * Statuses that no test returns: NO_SPACE, NO_MEMORY and NOT_FOUND, which the collection does not
 * return. The tests run on the comparison geometry, 16 sectors of 4096 bytes programmed one byte at
 * a time. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <unity.h>
#include <zms_kv/zms_kv.h>

#define SECTOR_SIZE_BYTES 4096U
#define SECTOR_COUNT      16U
#define VALUE_BYTES       3U

static struct fsim_device *test_device;
static struct zms_kv *test_adapter;
static struct choice_driver *test_choices;

/* Key 0x6B as the four-byte little-endian id that the adapter reads. */
static const uint8_t test_key[] = {0x6BU, 0x00U, 0x00U, 0x00U};
static const uint8_t test_value[VALUE_BYTES] = {0x01U, 0x02U, 0x03U};

void setUp(void)
{
}

void tearDown(void)
{
    zms_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
}

static struct kv_store create_unmounted_store(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    return zms_kv_as_store(test_adapter);
}

static struct kv_store create_formatted_store(void)
{
    const struct kv_store store = create_unmounted_store();
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_format(test_adapter));
    return store;
}

static const struct kv_maintenance *maintenance_of(const struct kv_store *store)
{
    TEST_ASSERT_NOT_NULL(store->maintenance);
    return store->maintenance;
}

static void expect_condition(bool condition, const char *message)
{
    TEST_ASSERT_TRUE_MESSAGE(condition, message);
}

static uint64_t operation_count(void)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    return stats.operation_count;
}

static void read_erase_counts(uint64_t *counts)
{
    for (size_t sector = 0U; sector < SECTOR_COUNT; ++sector) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_get_erase_count(test_device, sector, &counts[sector]));
    }
}

/* Asserts that the sectors listed in `erased` were erased once since `before` and every other
 * sector not at all. */
static void expect_erases_since(const uint64_t *before, const size_t *erased, size_t erased_count)
{
    uint64_t after[SECTOR_COUNT] = {0U};
    uint64_t expected[SECTOR_COUNT] = {0U};

    read_erase_counts(after);
    for (size_t sector = 0U; sector < SECTOR_COUNT; ++sector) {
        after[sector] -= before[sector];
    }
    for (size_t index = 0U; index < erased_count; ++index) {
        expected[erased[index]] = 1U;
    }
    TEST_ASSERT_EQUAL_UINT64_ARRAY(expected, after, SECTOR_COUNT);
}

static void expect_test_key(const struct kv_store *store)
{
    uint8_t output[VALUE_BYTES] = {0U};
    size_t length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->get(store->context, test_key, sizeof(test_key),
                                                   output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(VALUE_BYTES, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(test_value, output, VALUE_BYTES);
}

/* Calls the collection and asserts the erases of that call. */
static void collect_and_expect_erases(const struct kv_store *store, const size_t *erased,
                                      size_t erased_count)
{
    uint64_t before[SECTOR_COUNT] = {0U};

    read_erase_counts(before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(store)->collect(store->context));
    expect_erases_since(before, erased, erased_count);
}

static void test_the_store_offers_a_collection_and_no_transactions_or_snapshots(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    expect_condition(maintenance->collect != NULL, "collect is offered");
    expect_condition(maintenance->transaction_begin == NULL, "transactions are absent");
    expect_condition(maintenance->snapshot_take == NULL, "snapshots are absent");
}

/* The store starts in sector 0. The first call closes it and activates sector 1, which has never
 * been used and is erased, and the sector after it, sector 2, is not closed, so nothing is copied
 * and it is erased. Each later call activates a used sector and erases the one after it, which
 * has not been used either, so exactly one sector is erased: sector k + 1 for the call number k. */
static void test_the_first_collections_erase_the_sectors_that_follow_the_active_one(void)
{
    static const size_t first[2] = {1U, 2U};
    static const size_t second[1] = {3U};
    static const size_t third[1] = {4U};
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  test_value, sizeof(test_value)));
    collect_and_expect_erases(&store, first, 2U);
    collect_and_expect_erases(&store, second, 1U);
    collect_and_expect_erases(&store, third, 1U);
    expect_test_key(&store);
}

/* Call 15 activates sector 15 and collects sector 0, which is closed and holds the live key: the
 * key is copied into sector 15 and sector 0 is erased. Call 16 wraps to sector 0 and collects
 * sector 1. The key stays readable after each call. */
static void test_the_collection_that_reaches_the_first_sector_copies_its_live_key(void)
{
    static const size_t sector_zero[1] = {0U};
    static const size_t sector_one[1] = {1U};
    static const size_t sector_two_after_first[2] = {1U, 2U};
    const struct kv_store store = create_formatted_store();
    size_t erased_next[1] = {0U};

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  test_value, sizeof(test_value)));
    collect_and_expect_erases(&store, sector_two_after_first, 2U);
    for (size_t call = 2U; call <= 14U; ++call) {
        erased_next[0] = call + 1U;
        collect_and_expect_erases(&store, erased_next, 1U);
    }
    collect_and_expect_erases(&store, sector_zero, 1U);
    expect_test_key(&store);
    collect_and_expect_erases(&store, sector_one, 1U);
    expect_test_key(&store);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    expect_test_key(&store);
}

/* A collection that a power cut interrupts at its first flash operation returns IO_ERROR, and the
 * store reopens with its key. */
static void test_a_collection_cut_before_its_first_operation_returns_io_error(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  test_value, sizeof(test_value)));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, operation_count() + 1U, test_choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, maintenance_of(&store)->collect(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    expect_test_key(&store);
}

/* The library refuses a sector switch before it is mounted (-EACCES), which is IO_ERROR. */
static void test_the_collection_of_an_adapter_that_is_not_mounted_returns_io_error(void)
{
    const struct kv_store store = create_unmounted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, maintenance_of(&store)->collect(store.context));
}

static void test_the_collection_refuses_a_null_adapter(void)
{
    const struct kv_store store = zms_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance_of(&store)->collect(store.context));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_store_offers_a_collection_and_no_transactions_or_snapshots);
    RUN_TEST(test_the_first_collections_erase_the_sectors_that_follow_the_active_one);
    RUN_TEST(test_the_collection_that_reaches_the_first_sector_copies_its_live_key);
    RUN_TEST(test_a_collection_cut_before_its_first_operation_returns_io_error);
    RUN_TEST(test_the_collection_of_an_adapter_that_is_not_mounted_returns_io_error);
    RUN_TEST(test_the_collection_refuses_a_null_adapter);
    return UNITY_END();
}
