/* The explicit collection of the littlefs adapter: lfs_fs_gc. It restores consistency, compacts
 * each metadata pair whose commits reach past the threshold of lfs.c (the default,
 * block_size - block_size / 8 bytes, when the configuration leaves compact_thresh zero) or that
 * is not erased, and populates the allocator's lookahead; it changes no key or value. The root
 * directory is the metadata pair of blocks 0 and 1, and a compaction writes the live content into
 * the block of the pair that is not active, which it erases first.
 *
 * Statuses that no test returns: NO_SPACE, NO_MEMORY and NOT_FOUND, which lfs_fs_gc does not
 * return for a mounted store here. The tests run on the comparison geometry, 16 blocks of 4096
 * bytes programmed one byte at a time. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <littlefs_kv/littlefs_kv.h>
#include <unity.h>

#define BLOCK_SIZE_BYTES 4096U
#define BLOCK_COUNT      16U
#define IMAGE_BYTES      ((size_t)BLOCK_SIZE_BYTES * BLOCK_COUNT)
#define VALUE_BYTES      16U
/* block_size - block_size / 8: the threshold of lfs_fs_gc_ in lfs.c for compact_thresh 0. */
#define COMPACTION_THRESHOLD_BYTES 3584U
#define ERASED_BYTE                0xFFU
#define PUT_LIMIT                  400U
#define COMPACTED_ROOT_BYTES       122U

static struct fsim_device *test_device;
static struct lfs_kv *test_adapter;
static struct choice_driver *test_choices;

void setUp(void)
{
}

void tearDown(void)
{
    lfs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
}

static struct kv_store create_unmounted_store(void)
{
    const struct fsim_geometry flash_geometry = {.sector_size_bytes = BLOCK_SIZE_BYTES,
                                                 .sector_count = BLOCK_COUNT,
                                                 .read_unit_bytes = 1U,
                                                 .program_unit_bytes = 1U};
    const struct lfs_kv_geometry geometry = {.block_size_bytes = BLOCK_SIZE_BYTES,
                                             .block_count = BLOCK_COUNT,
                                             .read_size_bytes = 1U,
                                             .program_size_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&flash_geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_create(test_device, &geometry, &test_adapter));
    return lfs_kv_as_store(test_adapter);
}

static struct kv_store create_formatted_store(void)
{
    const struct kv_store store = create_unmounted_store();
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_format_and_mount(test_adapter));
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

static uint32_t block_revision(size_t block)
{
    uint8_t word[4] = {0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, block * BLOCK_SIZE_BYTES, word, sizeof(word)));
    return (uint32_t)word[0] | ((uint32_t)word[1] << 8U) | ((uint32_t)word[2] << 16U) |
           ((uint32_t)word[3] << 24U);
}

/* The block of the root pair that holds the newest revision. */
static size_t active_root_block(void)
{
    return block_revision(1U) > block_revision(0U) ? 1U : 0U;
}

/* The bytes of the active root block up to its last programmed byte. */
static size_t root_used_bytes(void)
{
    static uint8_t block[BLOCK_SIZE_BYTES];
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_read(test_device, active_root_block() * BLOCK_SIZE_BYTES, block, sizeof(block)));
    size_t used = BLOCK_SIZE_BYTES;
    while (used > 0U && block[used - 1U] == ERASED_BYTE) {
        --used;
    }
    return used;
}

static void put_key(const struct kv_store *store, uint8_t key_id, uint8_t fill)
{
    const uint8_t key[2] = {0x00U, key_id};
    uint8_t value[VALUE_BYTES];
    memset(value, fill, sizeof(value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store->put(store->context, key, sizeof(key), value, sizeof(value)));
}

static void expect_key(const struct kv_store *store, uint8_t key_id, uint8_t fill)
{
    const uint8_t key[2] = {0x00U, key_id};
    uint8_t expected[VALUE_BYTES];
    uint8_t output[VALUE_BYTES] = {0U};
    size_t length = 0U;
    memset(expected, fill, sizeof(expected));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->get(store->context, key, sizeof(key), output,
                                                   sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(VALUE_BYTES, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, output, VALUE_BYTES);
}

/* Overwrites key 1 until the active root block holds more than the compaction threshold, and
 * returns the number of puts. */
static size_t fill_root_past_the_threshold(const struct kv_store *store)
{
    size_t puts = 0U;
    while (root_used_bytes() <= COMPACTION_THRESHOLD_BYTES && puts < PUT_LIMIT) {
        put_key(store, 1U, (uint8_t)puts);
        ++puts;
    }
    expect_condition(puts < PUT_LIMIT, "the root block passes the compaction threshold");
    return puts;
}

static void test_the_store_offers_a_collection_and_no_transactions_or_snapshots(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    expect_condition(maintenance->collect != NULL, "collect is offered");
    expect_condition(maintenance->transaction_begin == NULL, "transactions are absent");
    expect_condition(maintenance->snapshot_take == NULL, "snapshots are absent");
}

/* A freshly formatted store has nothing to compact and no inconsistency: the collection erases no
 * block and programs no byte. */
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

/* One put leaves the root block far below the threshold, so the collection changes nothing. */
static void test_collection_below_the_threshold_erases_nothing_and_changes_no_byte(void)
{
    static uint8_t before_image[IMAGE_BYTES];
    static uint8_t after_image[IMAGE_BYTES];
    uint64_t erases_before[BLOCK_COUNT] = {0U};
    const struct kv_store store = create_formatted_store();

    put_key(&store, 1U, 0x11U);
    read_image(before_image);
    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    read_image(after_image);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(before_image, after_image, IMAGE_BYTES);
    expect_erases_since(erases_before, BLOCK_COUNT);
    expect_key(&store, 1U, 0x11U);
}

/* With the active root block past the threshold the collection compacts it: exactly one block is
 * erased, the one of the pair that is not active, and the live content moves there. The compacted
 * block holds the two live files and nothing else: the revision (4 bytes), the superblock's name
 * tag and "littlefs" (4 + 8) and its struct tag and 24-byte struct (4 + 24), for each of the two
 * files a name tag and the 5-character name and a struct tag and the 16-byte value
 * (4 + 5 + 4 + 16 each), the soft tail tag and its pair (4 + 8) and the commit tag and its
 * checksum (4 + 4): 122 bytes, as the dump of the block shows. */
static void test_collection_past_the_threshold_compacts_the_root_into_the_other_block(void)
{
    uint64_t erases_before[BLOCK_COUNT] = {0U};
    const struct kv_store store = create_formatted_store();

    put_key(&store, 2U, 0x22U);
    const size_t puts = fill_root_past_the_threshold(&store);
    const size_t active_before = active_root_block();

    read_erase_counts(erases_before);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance_of(&store)->collect(store.context));
    expect_erases_since(erases_before, 1U - active_before);
    TEST_ASSERT_EQUAL_size_t(1U - active_before, active_root_block());
    TEST_ASSERT_EQUAL_size_t(COMPACTED_ROOT_BYTES, root_used_bytes());
    expect_key(&store, 2U, 0x22U);
    expect_key(&store, 1U, (uint8_t)(puts - 1U));
}

/* A collection that a power cut interrupts at its first flash operation returns IO_ERROR, and the
 * store reopens with its content. */
static void test_a_collection_cut_before_its_first_operation_returns_io_error(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    const struct kv_store store = create_formatted_store();

    put_key(&store, 2U, 0x22U);
    fill_root_past_the_threshold(&store);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, operation_count() + 1U, test_choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, maintenance_of(&store)->collect(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    expect_key(&store, 2U, 0x22U);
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
    const struct kv_store store = lfs_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance_of(&store)->collect(store.context));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_store_offers_a_collection_and_no_transactions_or_snapshots);
    RUN_TEST(test_collection_of_a_fresh_store_erases_nothing_and_changes_no_byte);
    RUN_TEST(test_collection_below_the_threshold_erases_nothing_and_changes_no_byte);
    RUN_TEST(test_collection_past_the_threshold_compacts_the_root_into_the_other_block);
    RUN_TEST(test_a_collection_cut_before_its_first_operation_returns_io_error);
    RUN_TEST(test_the_collection_refuses_an_adapter_that_is_not_mounted);
    RUN_TEST(test_the_collection_refuses_a_null_adapter);
    return UNITY_END();
}
