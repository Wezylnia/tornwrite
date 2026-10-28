/* The explicit collection of the SPIFFS adapter: SPIFFS_gc_quick with no free page allowed. It
 * scans the blocks in order and erases the first block whose entries are all deleted, once per
 * call; a block with a free or a live entry is never chosen, so it moves no page. When no block
 * qualifies the library returns SPIFFS_ERR_NO_DELETED_BLOCKS, which the adapter reports as OK
 * because a collection that finds nothing to reclaim has accomplished nothing and failed at
 * nothing. The library's other entry point, SPIFFS_gc, makes room for a given number of bytes and
 * returns at once when there is room, so it is not a collection of what is reclaimable.
 *
 * Statuses that no test returns: NO_SPACE, NO_MEMORY and NOT_FOUND, which the collection does not
 * return. The tests run on the comparison geometry, 16 blocks of 4096 bytes programmed one byte at
 * a time. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <spiffs_kv/spiffs_kv.h>
#include <unity.h>

#define BLOCK_SIZE_BYTES 4096U
#define BLOCK_COUNT      16U
#define IMAGE_BYTES      ((size_t)BLOCK_SIZE_BYTES * BLOCK_COUNT)
#define VALUE_BYTES      3U
#define KEY_COUNT        20U

static struct fsim_device *test_device;
static struct spiffs_kv *test_adapter;
static struct choice_driver *test_choices;

void setUp(void)
{
}

void tearDown(void)
{
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
}

static struct kv_store create_unmounted_store(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = BLOCK_SIZE_BYTES,
                                           .sector_count = BLOCK_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_create(test_device, &test_adapter));
    return spiffs_kv_as_store(test_adapter);
}

static struct kv_store create_formatted_store(void)
{
    const struct kv_store store = create_unmounted_store();
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_format(test_adapter));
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

static void read_image(uint8_t *image)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, 0U, image, IMAGE_BYTES));
}

static void read_erase_counts(uint64_t *counts)
{
    for (size_t block = 0U; block < BLOCK_COUNT; ++block) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_get_erase_count(test_device, block, &counts[block]));
    }
}

/* Asserts that block `erased_block` was erased once since `before` and every other block not at
 * all; a block of BLOCK_COUNT or more asserts that none was erased. */
static void expect_erases_since(const uint64_t *before, size_t erased_block)
{
    uint64_t after[BLOCK_COUNT] = {0U};
    uint64_t expected[BLOCK_COUNT] = {0U};

    read_erase_counts(after);
    for (size_t block = 0U; block < BLOCK_COUNT; ++block) {
        after[block] -= before[block];
    }
    if (erased_block < BLOCK_COUNT) {
        expected[erased_block] = 1U;
    }
    TEST_ASSERT_EQUAL_UINT64_ARRAY(expected, after, BLOCK_COUNT);
}

static void make_key(uint8_t key_id, uint8_t *key)
{
    key[0] = 0x12U;
    key[1] = key_id;
}

static void put_key(const struct kv_store *store, uint8_t key_id, uint8_t fill)
{
    uint8_t key[2];
    uint8_t value[VALUE_BYTES];
    make_key(key_id, key);
    memset(value, fill, sizeof(value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store->put(store->context, key, sizeof(key), value, sizeof(value)));
}

static void remove_key(const struct kv_store *store, uint8_t key_id)
{
    uint8_t key[2];
    make_key(key_id, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->remove(store->context, key, sizeof(key)));
}

static void expect_key(const struct kv_store *store, uint8_t key_id, uint8_t fill)
{
    uint8_t key[2];
    uint8_t expected[VALUE_BYTES];
    uint8_t output[VALUE_BYTES] = {0U};
    size_t length = 0U;
    make_key(key_id, key);
    memset(expected, fill, sizeof(expected));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->get(store->context, key, sizeof(key), output,
                                                   sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(VALUE_BYTES, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, output, VALUE_BYTES);
}

static void put_keys(const struct kv_store *store, uint8_t count)
{
    for (uint8_t key_id = 0U; key_id < count; ++key_id) {
        put_key(store, key_id, (uint8_t)(0x40U + key_id));
    }
}

static void remove_keys(const struct kv_store *store, uint8_t count)
{
    for (uint8_t key_id = 0U; key_id < count; ++key_id) {
        remove_key(store, key_id);
    }
}

/* Writes KEY_COUNT keys, then removes all but the last, so that the first blocks hold only deleted
 * entries and the block of the last key holds a live one. */
static void fill_and_delete_all_but_the_last_key(const struct kv_store *store)
{
    put_keys(store, KEY_COUNT);
    remove_keys(store, KEY_COUNT - 1U);
}

static void test_the_store_offers_a_collection_and_no_transactions_or_snapshots(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    expect_condition(maintenance->collect != NULL, "collect is offered");
    expect_condition(maintenance->transaction_begin == NULL, "transactions are absent");
    expect_condition(maintenance->snapshot_take == NULL, "snapshots are absent");
}

/* A freshly formatted store has no deleted block: no block is erased, no byte changes, and the
 * library's answer SPIFFS_ERR_NO_DELETED_BLOCKS is reported as OK. */
static void test_collection_of_a_fresh_store_erases_nothing_and_changes_no_byte(void)
{
    static uint8_t before_image[IMAGE_BYTES];
    static uint8_t after_image[IMAGE_BYTES];
    uint64_t erases_before[BLOCK_COUNT] = {0U};
    const struct kv_store store = create_formatted_store();

    read_image(before_image);
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    read_image(after_image);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(before_image, after_image, IMAGE_BYTES);
    expect_erases_since(erases_before, BLOCK_COUNT);
}

/* Each call erases the lowest block that holds only deleted entries and no free one. A key is one
 * file of two pages, an index header and a data page, and a block of 16 pages of 256 bytes has
 * one object lookup page and 15 data pages. The 20 keys take 40 pages: keys 0 to 14 fill blocks 0
 * and 1, which are wholly deleted once those keys are removed, and keys 15 to 19 take 10 of the 15
 * pages of block 2, which keeps a free page and the live key 19. So the first call erases block 0,
 * the second block 1, and the third finds no block and erases nothing. The live key stays readable
 * throughout. */
static void test_each_collection_erases_the_first_fully_deleted_block(void)
{
    uint64_t erases_before[BLOCK_COUNT] = {0U};
    const struct kv_store store = create_formatted_store();

    fill_and_delete_all_but_the_last_key(&store);
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    expect_erases_since(erases_before, 0U);
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    expect_erases_since(erases_before, 1U);
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    expect_erases_since(erases_before, BLOCK_COUNT);
    expect_key(&store, KEY_COUNT - 1U, (uint8_t)(0x40U + KEY_COUNT - 1U));
}

/* A block whose entries are all deleted but that keeps one free page is not collected, because the
 * collection allows no free page: 22 keys take 44 pages, which fill blocks 0 and 1 and take 14 of
 * the 15 data pages of block 2, so block 2 keeps one free page after every key is removed. The
 * first call erases block 0, the second block 1, and the third finds no block. */
static void test_a_deleted_block_that_keeps_a_free_page_is_not_collected(void)
{
    uint64_t erases_before[BLOCK_COUNT] = {0U};
    const struct kv_store store = create_formatted_store();

    put_keys(&store, 22U);
    remove_keys(&store, 22U);
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    expect_erases_since(erases_before, 0U);
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    expect_erases_since(erases_before, 1U);
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    expect_erases_since(erases_before, BLOCK_COUNT);
}

/* A collection that a power cut interrupts at its first flash operation returns IO_ERROR; the
 * store reopens with its live key and the next collection erases the block that the cut spared. */
static void test_a_collection_cut_before_its_first_operation_returns_io_error(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    uint64_t erases_before[BLOCK_COUNT] = {0U};
    const struct kv_store store = create_formatted_store();

    fill_and_delete_all_but_the_last_key(&store);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, operation_count() + 1U, test_choices));
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, maintenance_of(&store)->collect(store.context));
    expect_erases_since(erases_before, BLOCK_COUNT);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    expect_key(&store, KEY_COUNT - 1U, (uint8_t)(0x40U + KEY_COUNT - 1U));
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    expect_erases_since(erases_before, 0U);
}

/* An adapter that is not mounted has no file system to collect. */
static void test_the_collection_refuses_an_adapter_that_is_not_mounted(void)
{
    const struct kv_store store = create_unmounted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance_of(&store)->collect(store.context));
}

static void test_the_collection_refuses_a_null_adapter(void)
{
    const struct kv_store store = spiffs_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance_of(&store)->collect(store.context));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_store_offers_a_collection_and_no_transactions_or_snapshots);
    RUN_TEST(test_collection_of_a_fresh_store_erases_nothing_and_changes_no_byte);
    RUN_TEST(test_each_collection_erases_the_first_fully_deleted_block);
    RUN_TEST(test_a_collection_cut_before_its_first_operation_returns_io_error);
    RUN_TEST(test_a_deleted_block_that_keeps_a_free_page_is_not_collected);
    RUN_TEST(test_the_collection_refuses_an_adapter_that_is_not_mounted);
    RUN_TEST(test_the_collection_refuses_a_null_adapter);
    return UNITY_END();
}
