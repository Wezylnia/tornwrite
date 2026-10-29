/* The adapter reports a failed erase or program of a worn sector to LittleFS as a corrupt block
 * (LFS_ERR_CORRUPT), which the library answers by moving the data to another block where it can,
 * and reports any other failure of the flash as an I/O error.
 *
 * The device has 8 sectors of 256 bytes and an endurance of 2 erases per sector. Formatting erases
 * blocks 0 and 1 once each. A put of a 100-byte value, which does not fit the inline limit of a
 * 256-byte block, writes the value to a block of its own. In a store without wear the first put
 * erases block 2 and the second erases blocks 3 and 0: block 3 takes the second value, and block 0
 * is the half of the root pair that the compaction of the second put rewrites.
 *
 * Statuses that no test returns: NO_MEMORY, from the host allocation of the adapter. */

#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <littlefs_kv/littlefs_kv.h>
#include <unity.h>

#define SECTOR_COUNT     8U
#define SECTOR_BYTES     256U
#define ENDURANCE_ERASES 2U
#define VALUE_BYTES      100U
#define VALUE_FILL       0xA5U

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

/* Attaches a driver that gives `values` to the first choices of the device, in order, and 0 to
 * every later one. The choices of the device are the end-of-life choice of a worn sector, 0 to
 * complete the operation and 1 to fail it, and the choices that settle the bits of a failed
 * operation. */
static void attach_choices(const uint32_t *values, size_t count)
{
    choice_driver_destroy(test_choices);
    test_choices = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(values, count, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, test_choices));
}

/* Creates a formatted store on the device with the endurance above. */
static struct kv_store open_store(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 16U,
                                           .program_unit_bytes = 16U};
    const struct lfs_kv_geometry lfs_geometry = {.block_size_bytes = SECTOR_BYTES,
                                                 .block_count = SECTOR_COUNT,
                                                 .read_size_bytes = 16U,
                                                 .program_size_bytes = 16U};
    struct fsim_profile profile = fsim_profile_generic_nor;

    profile.endurance_erases = ENDURANCE_ERASES;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&geometry, &profile, &test_device));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK,
                          lfs_kv_create(test_device, &lfs_geometry, &test_adapter));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_format_and_mount(test_adapter));
    return lfs_kv_as_store(test_adapter);
}

/* Erases the sector until its erase count reaches the endurance, so that it is worn. */
static void wear_sector(size_t sector)
{
    uint64_t count = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(test_device, sector, &count));
    for (; count < ENDURANCE_ERASES; ++count) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(test_device, sector));
    }
}

/* Wears a sector that holds data and writes the data back. The program of a worn sector draws an
 * end-of-life choice, which a driver of zeros completes. */
static void wear_sector_keeping_its_content(size_t sector)
{
    uint8_t content[SECTOR_BYTES];
    const size_t address = sector * SECTOR_BYTES;

    attach_choices(NULL, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, address, content, sizeof(content)));
    wear_sector(sector);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, address, content, sizeof(content)));
}

static void expect_erase_counts(const uint64_t expected[SECTOR_COUNT])
{
    for (size_t sector = 0U; sector < SECTOR_COUNT; ++sector) {
        uint64_t count = UINT64_MAX;

        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(test_device, sector, &count));
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected[sector], count, "erase count of the sector");
    }
}

static void expect_value(const struct kv_store *store, uint8_t key_byte)
{
    const uint8_t key[] = {key_byte, 0x02U};
    uint8_t expected[VALUE_BYTES];
    uint8_t observed[VALUE_BYTES] = {0U};
    size_t observed_length = 0U;

    memset(expected, VALUE_FILL, sizeof(expected));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->get(store->context, key, sizeof(key), observed,
                                                   sizeof(observed), &observed_length));
    TEST_ASSERT_EQUAL_UINT32(VALUE_BYTES, observed_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, observed, VALUE_BYTES);
}

static enum kv_status put_value(const struct kv_store *store, uint8_t key_byte)
{
    const uint8_t key[] = {key_byte, 0x02U};
    uint8_t value[VALUE_BYTES];

    memset(value, VALUE_FILL, sizeof(value));
    return store->put(store->context, key, sizeof(key), value, sizeof(value));
}

/* Block 2, the block of the first value, is worn, so its erase draws an end-of-life choice, and
 * the choice 1 fails it. The failed erase reaches LittleFS as LFS_ERR_CORRUPT. lfs_file_outline
 * moves the value out of its inline storage with lfs_file_relocate (lines 3340 to 3343 of lfs.c),
 * which answers the corrupt block by allocating the next one (lines 3278 to 3282 and 3330 to 3334):
 * block 2 counts the failed erase and block 3 takes the value. */
static void test_a_failed_erase_of_a_worn_block_moves_the_value_to_another_block(void)
{
    static const uint32_t failed_erase[] = {1U};
    static const uint64_t erase_counts[SECTOR_COUNT] = {1U, 1U, 3U, 1U, 0U, 0U, 0U, 0U};
    const struct kv_store store = open_store();

    wear_sector(2U);
    attach_choices(failed_erase, 1U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_value(&store, 0x01U));
    expect_erase_counts(erase_counts);
    expect_value(&store, 0x01U);
}

/* The erase of block 2 completes (choice 0) and the program of the value fails (choice 1). The
 * failed program reaches LittleFS as LFS_ERR_CORRUPT when the file is flushed, and lfs_file_flush
 * answers it with lfs_file_relocate (lines 3399 to 3411): block 2 counts its completed erase and
 * block 3 takes the value. */
static void test_a_failed_program_of_a_worn_block_moves_the_value_to_another_block(void)
{
    static const uint32_t failed_program[] = {0U, 1U};
    static const uint64_t erase_counts[SECTOR_COUNT] = {1U, 1U, 3U, 1U, 0U, 0U, 0U, 0U};
    const struct kv_store store = open_store();

    wear_sector(2U);
    attach_choices(failed_program, 2U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_value(&store, 0x01U));
    expect_erase_counts(erase_counts);
    expect_value(&store, 0x01U);
}

/* The compaction of the root pair at the second put erases block 0, which is worn after the first
 * put: the choice 1 fails the erase. LittleFS cannot move the root pair, the superblock, and
 * answers LFS_ERR_NOSPC (lines 2105 to 2108), which the adapter reports as NO_SPACE; the first
 * value stays readable. Block 0 counts the erase that wore it and the failed one. */
static void test_a_failed_erase_of_the_root_pair_leaves_no_space_and_keeps_the_first_value(void)
{
    static const uint32_t failed_erase[] = {1U};
    static const uint64_t erase_counts_before[SECTOR_COUNT] = {1U, 1U, 1U, 0U, 0U, 0U, 0U, 0U};
    static const uint64_t erase_counts_after[SECTOR_COUNT] = {3U, 1U, 1U, 1U, 0U, 0U, 0U, 0U};
    const struct kv_store store = open_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_value(&store, 0x01U));
    expect_erase_counts(erase_counts_before);
    wear_sector_keeping_its_content(0U);
    attach_choices(failed_erase, 1U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE, put_value(&store, 0x03U));
    expect_erase_counts(erase_counts_after);
    expect_value(&store, 0x01U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_failed_erase_of_a_worn_block_moves_the_value_to_another_block);
    RUN_TEST(test_a_failed_program_of_a_worn_block_moves_the_value_to_another_block);
    RUN_TEST(test_a_failed_erase_of_the_root_pair_leaves_no_space_and_keeps_the_first_value);
    return UNITY_END();
}
