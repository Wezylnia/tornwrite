/* Statuses that no test returns: NO_MEMORY, from the host allocation of the adapter in
 * lfs_kv_create, and from the library, which allocates nothing here because the adapter gives it
 * fixed buffers. */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <littlefs_kv/littlefs_kv.h>
#include <littlefs_kv/scan_target.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"

/* The seeded workloads: keys of the reference model. */
#define SEEDED_KEY_COUNT 24U

static struct fsim_device *test_device;
static struct lfs_kv *test_adapter;
static struct ref_model *test_model;
static struct wl_operation *test_operations;
static struct choice_driver *test_erase_choices;
static struct choice_driver *test_write_choices;
static uint32_t *test_erase_values;
static uint32_t *test_write_values;

/* The read and program units of the test device and of the store on it: 16 bytes unless a test
 * sets them. */
#define DEFAULT_UNIT_BYTES 16U
static uint32_t test_read_unit_bytes = DEFAULT_UNIT_BYTES;
static uint32_t test_program_unit_bytes = DEFAULT_UNIT_BYTES;

void setUp(void)
{
}

void tearDown(void)
{
    test_read_unit_bytes = DEFAULT_UNIT_BYTES;
    test_program_unit_bytes = DEFAULT_UNIT_BYTES;
    choice_driver_destroy(test_write_choices);
    test_write_choices = NULL;
    choice_driver_destroy(test_erase_choices);
    test_erase_choices = NULL;
    free(test_write_values);
    test_write_values = NULL;
    free(test_erase_values);
    test_erase_values = NULL;
    free(test_operations);
    test_operations = NULL;
    ref_model_destroy(test_model);
    test_model = NULL;
    lfs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static enum fsim_status create_test_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 32U,
                                           .read_unit_bytes = test_read_unit_bytes,
                                           .program_unit_bytes = test_program_unit_bytes};
    return fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device);
}

static enum lfs_kv_status create_format_test_store(void)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                             .block_count = 32U,
                                             .read_size_bytes = test_read_unit_bytes,
                                             .program_size_bytes = test_program_unit_bytes};
    enum lfs_kv_status status = lfs_kv_create(test_device, &geometry, &test_adapter);
    if (status == LFS_KV_STATUS_OK) {
        status = lfs_kv_format_and_mount(test_adapter);
    }
    return status;
}

static void test_format_mount_put_get_delete_and_remount(void)
{
    static const uint8_t key[] = {0x12U, 0x34U};
    static const uint8_t value[] = {0xA1U, 0xB2U, 0xC3U};
    uint8_t output[4] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));

    lfs_kv_destroy(test_adapter);
    test_adapter = NULL;
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                             .block_count = 32U,
                                             .read_size_bytes = 16U,
                                             .program_size_bytes = 16U};
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_create(test_device, &geometry, &test_adapter));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_mount(test_adapter));
    store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* kvapi leaves context to the caller; a store over no adapter refuses every call instead of
 * reading through a null pointer. */
static void test_store_calls_refuse_a_null_adapter(void)
{
    static const uint8_t key[] = {0x01U};
    static const uint8_t value[] = {0x02U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = lfs_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.reopen(store.context));
}

static void test_get_too_small_preserves_output(void)
{
    static const uint8_t key[] = {0x01U};
    static const uint8_t value[] = {0x10U, 0x20U, 0x30U};
    uint8_t output[2] = {0xA5U, 0xA6U};
    size_t output_length = 77U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_BUFFER_TOO_SMALL,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(77U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0xA5U, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xA6U, output[1]);
}

static void test_key_too_long_for_littlefs_name_is_rejected(void)
{
    static const uint8_t key[16] = {0U};
    static const uint8_t value[] = {0x01U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
}

static void test_empty_value_is_rejected_and_stores_no_key(void)
{
    static const uint8_t key[] = {0x21U};
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0xEEU};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* A value holds at most LFS_KV_MAX_VALUE_BYTES; a longer one is refused and stores no key. */
static void test_value_beyond_the_value_limit_is_rejected(void)
{
    static const uint8_t key[] = {0x22U};
    static const uint8_t value[LFS_KV_MAX_VALUE_BYTES + 1U] = {0x01U};
    uint8_t output[1] = {0xEEU};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

static void test_geometry_must_match_the_flash_device(void)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 2048U,
                                             .block_count = 33U,
                                             .read_size_bytes = 16U,
                                             .program_size_bytes = 16U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT,
                          lfs_kv_create(test_device, &geometry, &test_adapter));
    TEST_ASSERT_NULL(test_adapter);
}

#define LFS_TEST_DEVICE_BYTES       ((size_t)4096U * 32U)
#define LFS_TEST_SECTOR_COUNT       32U
#define LFS_TEST_ERASE_CHOICE_COUNT ((size_t)4096U * 8U)
#define LFS_TEST_WRITE_CHOICE_COUNT 65536U

static uint8_t test_flash_before[LFS_TEST_DEVICE_BYTES];
static uint8_t test_flash_after[LFS_TEST_DEVICE_BYTES];

/* Every erase and program choice is 1: an erase keeps each bit, and a weak program clears each bit
 * that the request clears, as the programmed state. */
static void prepare_all_one_choices(void)
{
    test_erase_values = malloc(LFS_TEST_ERASE_CHOICE_COUNT * sizeof(*test_erase_values));
    test_write_values = malloc(LFS_TEST_WRITE_CHOICE_COUNT * sizeof(*test_write_values));
    TEST_ASSERT_NOT_NULL(test_erase_values);
    TEST_ASSERT_NOT_NULL(test_write_values);
    for (size_t index = 0U; index < LFS_TEST_ERASE_CHOICE_COUNT; ++index) {
        test_erase_values[index] = 1U;
    }
    for (size_t index = 0U; index < LFS_TEST_WRITE_CHOICE_COUNT; ++index) {
        test_write_values[index] = 1U;
    }
}

/* Marks every sector weak with a torn erase that keeps each bit. Each erase is cut after it
 * completes, so the device reopens with the sector's bytes intact. */
static void mark_every_sector_weak(void)
{
    struct fsim_stats stats = {0U, 0U};
    for (size_t sector = 0U; sector < LFS_TEST_SECTOR_COUNT; ++sector) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_create_replay(test_erase_values, LFS_TEST_ERASE_CHOICE_COUNT,
                                                   &test_erase_choices));
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_device_arm_torn_erase(test_device, stats.operation_count + 1U,
                                                         sector, test_erase_choices));
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(test_device, sector));
        choice_driver_destroy(test_erase_choices);
        test_erase_choices = NULL;
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    }
}

/* Mounts the weak store with the write choices attached to the device. */
static void open_weak_store(void)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                             .block_count = 32U,
                                             .read_size_bytes = 16U,
                                             .program_size_bytes = 16U};
    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(test_write_values, LFS_TEST_WRITE_CHOICE_COUNT, &test_write_choices));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_create(test_device, &geometry, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_choice_driver(test_device, test_write_choices));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_mount(test_adapter));
}

/* The sum of the erase counts of every sector. */
static uint64_t total_erase_count(void)
{
    uint64_t total = 0U;
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, LFS_TEST_SECTOR_COUNT, &total));
    return total;
}

/* The erase count of one block. */
static uint64_t block_erase_count(size_t block)
{
    uint64_t count = 0U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(test_device, block, &count));
    return count;
}

/* The number of bits that are 1 in `before` and 0 in `after`. */
static uint64_t count_cleared_bits(const uint8_t *before, const uint8_t *after, size_t length_bytes)
{
    uint64_t count = 0U;
    for (size_t index = 0U; index < length_bytes; ++index) {
        const uint8_t cleared = (uint8_t)(before[index] & (uint8_t)~after[index]);
        for (uint32_t bit = 0U; bit < 8U; ++bit) {
            count += (cleared >> bit) & 1U;
        }
    }
    return count;
}

/* On a weak sector every bit that a program clears is one choice. With every choice 1, the choices
 * recorded by the put equal the bits it cleared, the value reads back, and the put erases nothing.
 */
static void test_weak_sector_writes_use_the_supplied_choice_driver(void)
{
    static const uint8_t key[] = {0x0AU};
    static const uint8_t value[] = {0xF0U, 0x0FU};
    uint8_t observed[sizeof(value)] = {0U};
    size_t observed_length = 0U;
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;

    prepare_all_one_choices();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store formatted_store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, formatted_store.put(formatted_store.context, key,
                                                            sizeof(key), value, sizeof(value)));
    lfs_kv_destroy(test_adapter);
    test_adapter = NULL;
    mark_every_sector_weak();
    open_weak_store();

    const struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, 0U, test_flash_before, LFS_TEST_DEVICE_BYTES));
    const uint64_t erase_count_before_put = total_erase_count();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, 0U, test_flash_after, LFS_TEST_DEVICE_BYTES));
    TEST_ASSERT_EQUAL_UINT64(erase_count_before_put, total_erase_count());

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), observed,
                                                  sizeof(observed), &observed_length));
    TEST_ASSERT_EQUAL_UINT32(sizeof(value), observed_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, observed, sizeof(value));
    const uint64_t cleared_bits =
        count_cleared_bits(test_flash_before, test_flash_after, LFS_TEST_DEVICE_BYTES);
    /* The put turns 554 bits from 1 to 0 in this layout, counted between the two images of the
     * device. */
    TEST_ASSERT_EQUAL_UINT64(554U, cleared_bits);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(test_write_choices, &recorded, &recorded_count));
    TEST_ASSERT_NOT_NULL(recorded);
    TEST_ASSERT_EQUAL_UINT64(cleared_bits, recorded_count);
}

/* Generates the seeded workload of `operation_total` operations into `test_operations`, and counts
 * the gets and the deletes of an absent key in it. */
static void generate_seeded_operations(uint64_t seed, size_t operation_total,
                                       size_t *absent_gets_out, size_t *absent_deletes_out)
{
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(seed, SEEDED_KEY_COUNT, test_operations, operation_total));
    TEST_ASSERT_TRUE(adapter_count_absent_operations(
        test_operations, operation_total, SEEDED_KEY_COUNT, absent_gets_out, absent_deletes_out));
}

/* Runs one seeded workload of `operation_total` operations, checking the store against the
 * reference model after every step. It checks the counts it is given: the gets and the deletes of
 * an absent key, from the presence model of the operations, and the sector erases of the run, from
 * the simulator's erase counts. The library writes each put into a new file, so the sectors are
 * reused. Releases everything it created. */
static void run_seeded_workload(uint64_t seed, size_t operation_total, size_t expected_absent_gets,
                                size_t expected_absent_deletes, uint64_t expected_erases_block_0,
                                uint64_t expected_erases_block_1)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK, ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES,
                                                          WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_total * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    generate_seeded_operations(seed, operation_total, &absent_gets, &absent_deletes);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_gets, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_deletes, absent_deletes);

    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    workload.store = &store;
    const uint64_t erases_before = total_erase_count();
    const uint64_t erases_before_block_0 = block_erase_count(0U);
    const uint64_t erases_before_block_1 = block_erase_count(1U);
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
    TEST_ASSERT_EQUAL_UINT64(expected_erases_block_0,
                             block_erase_count(0U) - erases_before_block_0);
    TEST_ASSERT_EQUAL_UINT64(expected_erases_block_1,
                             block_erase_count(1U) - erases_before_block_1);
    TEST_ASSERT_EQUAL_UINT64(expected_erases_block_0 + expected_erases_block_1,
                             total_erase_count() - erases_before);

    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    lfs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Three seeds from a fixed list, each run for 1,000 operations. Every key lives in the root
 * directory, so every erase falls on its metadata pair, blocks 0 and 1: each compaction of the pair
 * erases the block that it rewrites. The traces show 9 erases of block 0 and 8 of block 1 for the
 * first seed (17), and 11 of each for the others (22). The absent counts come from the generator
 * that docs/record-schema.md describes and a model in which a put makes its key present and a
 * delete absent, computed outside the code under test. */
static void test_seeded_workloads_match_reference_and_erase_sectors(void)
{
    run_seeded_workload(UINT64_C(0x7A11CE), 1000U, 188U, 191U, 9U, 8U);
    run_seeded_workload(UINT64_C(0x20261018), 1000U, 154U, 166U, 11U, 11U);
    run_seeded_workload(UINT64_C(0x20261019), 1000U, 143U, 151U, 11U, 11U);
}

/* The same three seeds on the geometry `16x4096-prog4` of the scan tools: one-byte reads and the
 * 4-byte program unit of the nRF52840 flash. Every erase still falls on the root pair, blocks 0
 * and 1, because the total of the two blocks equals the total of the device. Each commit is padded
 * to the program unit, 4 bytes here and 16 above, so the pair fills more slowly and is compacted
 * less often: 8 erases of block 0 and 7 of block 1 for the first seed (15), 8 and 8 for the
 * second (16), 9 and 8 for the third (17). The absent counts do not depend on the geometry. */
static void test_seeded_workloads_match_reference_on_the_four_byte_program_unit(void)
{
    test_read_unit_bytes = 1U;
    test_program_unit_bytes = 4U;
    run_seeded_workload(UINT64_C(0x7A11CE), 1000U, 188U, 191U, 8U, 7U);
    run_seeded_workload(UINT64_C(0x20261018), 1000U, 154U, 166U, 8U, 8U);
    run_seeded_workload(UINT64_C(0x20261019), 1000U, 143U, 151U, 9U, 8U);
}

/* Keys of 1 to LFS_KV_MAX_KEY_LENGTH_BYTES bytes are accepted, and the key of zero bytes is
 * refused. The longest key is read back. */
static void test_key_length_bounds_are_the_name_limit(void)
{
    uint8_t key[LFS_KV_MAX_KEY_LENGTH_BYTES];
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    memset(key, 0x5A, sizeof(key));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, 0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, 1U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, LFS_KV_MAX_KEY_LENGTH_BYTES,
                                                  value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, LFS_KV_MAX_KEY_LENGTH_BYTES,
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(1U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x01U, output[0]);
}

/* Values of 1 and of LFS_KV_MAX_VALUE_BYTES bytes are accepted. A capacity one below the longest
 * value is too small, and the capacity of the whole value reads it back. */
static void test_value_length_bounds_are_the_value_limit(void)
{
    static const uint8_t key[] = {0x41U};
    uint8_t value[LFS_KV_MAX_VALUE_BYTES];
    uint8_t output[LFS_KV_MAX_VALUE_BYTES];
    size_t output_length = 0U;

    for (size_t index = 0U; index < sizeof(value); ++index) {
        value[index] = (uint8_t)(index + 1U);
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, sizeof(key), value, 1U));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, key, sizeof(key), value, LFS_KV_MAX_VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, key, sizeof(key), output,
                                    LFS_KV_MAX_VALUE_BYTES - 1U, &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(LFS_KV_MAX_VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, LFS_KV_MAX_VALUE_BYTES);
}

/* Creates an adapter over the test device with `geometry` and destroys it again. Returns the status
 * of the create. */
static enum lfs_kv_status create_with_geometry(const struct lfs_kv_geometry *geometry)
{
    struct lfs_kv *adapter = NULL;
    const enum lfs_kv_status status = lfs_kv_create(test_device, geometry, &adapter);
    lfs_kv_destroy(adapter);
    return status;
}

/* Each geometry field is refused at zero and at a value the device or the cache cannot hold. The
 * read size equal to the cache and the block count equal to the device are accepted. */
static void test_geometry_fields_have_their_own_limits(void)
{
    struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                       .block_count = 32U,
                                       .read_size_bytes = 16U,
                                       .program_size_bytes = 16U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    geometry.block_size_bytes = 0U;
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT, create_with_geometry(&geometry));
    geometry.block_size_bytes = 4096U;
    geometry.block_count = 0U;
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT, create_with_geometry(&geometry));
    geometry.block_count = 32U;
    geometry.read_size_bytes = 0U;
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT, create_with_geometry(&geometry));
    geometry.read_size_bytes = 512U;
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT, create_with_geometry(&geometry));
    geometry.read_size_bytes = 256U;
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_with_geometry(&geometry));
    geometry.read_size_bytes = 16U;
    geometry.program_size_bytes = 0U;
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT, create_with_geometry(&geometry));
    geometry.program_size_bytes = 16U;
    geometry.block_count = 33U;
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT, create_with_geometry(&geometry));
    geometry.block_count = 32U;
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_with_geometry(&geometry));
}

/* A NULL device, geometry or output is refused, and the output stays NULL. */
static void test_create_refuses_null_arguments(void)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                             .block_count = 32U,
                                             .read_size_bytes = 16U,
                                             .program_size_bytes = 16U};
    struct lfs_kv *adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT, lfs_kv_create(NULL, &geometry, &adapter));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT,
                          lfs_kv_create(test_device, NULL, &adapter));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_INVALID_ARGUMENT,
                          lfs_kv_create(test_device, &geometry, NULL));
    TEST_ASSERT_NULL(adapter);
}

/* A formatted store is mounted, so mounting it again reports ALREADY_MOUNTED. */
static void test_mount_reports_already_mounted_when_the_store_is_mounted(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_ALREADY_MOUNTED, lfs_kv_format_and_mount(test_adapter));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_ALREADY_MOUNTED, lfs_kv_mount(test_adapter));
}

/* A blank device holds no LittleFS image, so mounting it reports LITTLEFS_ERROR. */
static void test_mount_of_a_blank_device_reports_littlefs_error(void)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                             .block_count = 32U,
                                             .read_size_bytes = 16U,
                                             .program_size_bytes = 16U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_create(test_device, &geometry, &test_adapter));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_LITTLEFS_ERROR, lfs_kv_mount(test_adapter));
}

/* Key `index` is four bytes, big-endian. */
static void fill_key(uint32_t index, uint8_t key[4])
{
    key[0] = (uint8_t)(index >> 24U);
    key[1] = (uint8_t)(index >> 16U);
    key[2] = (uint8_t)(index >> 8U);
    key[3] = (uint8_t)index;
}

/* The value of key `index` is the full length of values, each byte offset by the key's index. */
static void fill_value(uint32_t index, uint8_t value[LFS_KV_MAX_VALUE_BYTES])
{
    for (size_t position = 0U; position < LFS_KV_MAX_VALUE_BYTES; ++position) {
        value[position] = (uint8_t)(index + position);
    }
}

/* Puts keys until the filesystem refuses one with NO_SPACE. The refused key stays absent, and the
 * last key that was stored still reads back its value. */
static void test_put_into_a_full_filesystem_reports_no_space(void)
{
    uint8_t key[4];
    uint8_t value[LFS_KV_MAX_VALUE_BYTES];
    uint8_t output[LFS_KV_MAX_VALUE_BYTES];
    size_t output_length = 0U;
    uint32_t stored = 0U;
    bool refused = false;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    for (uint32_t index = 0U; index < 1000U && !refused; ++index) {
        fill_key(index, key);
        fill_value(index, value);
        const enum kv_status status =
            store.put(store.context, key, sizeof(key), value, sizeof(value));
        refused = status == KV_STATUS_NO_SPACE;
        if (!refused) {
            TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, status);
            stored = index + 1U;
        }
    }
    TEST_ASSERT_TRUE(refused);
    /* The store takes 82 keys of this size on this layout before the first NO_SPACE. */
    TEST_ASSERT_EQUAL_UINT32(82U, stored);
    fill_key(stored - 1U, key);
    fill_value(stored - 1U, value);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    fill_key(stored, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* A power cut before the first operation of a put makes the put fail with IO_ERROR, and the key
 * stays absent. */
static void test_put_cut_by_a_power_cut_reports_io_error(void)
{
    static const uint8_t key[] = {0x31U};
    static const uint8_t value[] = {0x01U};
    static const uint32_t cut_before_the_operation[] = {0U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_write_choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(test_device, stats.operation_count + 1U, test_write_choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* A NULL value buffer is valid only with a zero capacity. With a nonzero capacity the call is
 * refused before the library reads anything; with a zero capacity it reports that the value does
 * not fit. Neither call changes the length output. */
static void test_get_accepts_a_null_buffer_only_with_a_zero_capacity(void)
{
    static const uint8_t key[] = {0x01U};
    static const uint8_t value[] = {0x10U, 0x20U, 0x30U};
    size_t output_length = 77U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, key, sizeof(key), NULL, 0U, &output_length));
    TEST_ASSERT_EQUAL_UINT32(77U, output_length);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, key, sizeof(key), NULL, 16U, &output_length));
    TEST_ASSERT_EQUAL_UINT32(77U, output_length);
}

/* The flash image of the test device, read whole by the in-place tests. */
static uint8_t test_flash_image[32U * 4096U];

static enum lfs_kv_status create_format_test_store_with_mode(enum lfs_kv_put_mode put_mode)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                             .block_count = 32U,
                                             .read_size_bytes = 16U,
                                             .program_size_bytes = 16U};
    enum lfs_kv_status status =
        lfs_kv_create_with_put_mode(test_device, &geometry, put_mode, &test_adapter);

    if (status == LFS_KV_STATUS_OK) {
        status = lfs_kv_format_and_mount(test_adapter);
    }
    return status;
}

/* Returns how many times `text` occurs in the flash image of the test device, read at the call. */
static size_t flash_image_occurrences(const char *text)
{
    const size_t text_length = strlen(text);
    size_t count = 0U;

    TEST_ASSERT_EQUAL(FSIM_STATUS_OK,
                      fsim_read(test_device, 0U, test_flash_image, sizeof(test_flash_image)));
    for (size_t offset = 0U; offset + text_length <= sizeof(test_flash_image); ++offset) {
        if (memcmp(test_flash_image + offset, text, text_length) == 0) {
            ++count;
        }
    }
    return count;
}

static void test_in_place_put_names_the_key_file_and_writes_no_staging_file(void)
{
    const uint8_t key[] = {0xA5U, 0x5AU};
    const uint8_t value[] = {1U, 2U, 3U};

    TEST_ASSERT_EQUAL(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, create_format_test_store_with_mode(LFS_KV_PUT_IN_PLACE));
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.put(store.context, key, sizeof(key), value, sizeof(value)));
    /* LittleFS writes a file's name once, in the commit that creates the file (lfs.c lines 3125 to
     * 3128): the key's name occurs once, and the staging name does not occur. */
    TEST_ASSERT_EQUAL_UINT(1U, flash_image_occurrences("ka55a"));
    TEST_ASSERT_EQUAL_UINT(0U, flash_image_occurrences("ta55a"));
}

static void test_staged_put_leaves_the_staging_name_in_flash(void)
{
    const uint8_t key[] = {0xA5U, 0x5AU};
    const uint8_t value[] = {1U, 2U, 3U};

    TEST_ASSERT_EQUAL(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, create_format_test_store_with_mode(LFS_KV_PUT_STAGED));
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.put(store.context, key, sizeof(key), value, sizeof(value)));
    /* The staging name is written once, by the commit that creates the staging file (lfs.c lines
     * 3125 to 3128). The rename that follows writes the key's name and deletes the staging entry
     * without rewriting its name (lfs.c lines 4062 to 4070), so the staging name occurs once. */
    TEST_ASSERT_EQUAL_UINT(1U, flash_image_occurrences("ta55a"));
}

static void test_create_with_a_put_mode_outside_the_enumeration_is_rejected(void)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                             .block_count = 32U,
                                             .read_size_bytes = 16U,
                                             .program_size_bytes = 16U};

    TEST_ASSERT_EQUAL(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_INVALID_ARGUMENT,
                      lfs_kv_create_with_put_mode(
                          test_device, &geometry,
                          /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
                          (enum lfs_kv_put_mode) - 1, &test_adapter));
    TEST_ASSERT_NULL(test_adapter);
}

/* The in-place scan target creates its adapter in the in-place put mode: a put names the key file
 * and writes no staging file. */
static void test_in_place_scan_target_puts_in_place(void)
{
    const uint8_t key[] = {0xA5U, 0x5AU};
    const uint8_t value[] = {1U, 2U, 3U};
    const struct scan_target *target = littlefs_in_place_scan_target();
    void *adapter = NULL;

    TEST_ASSERT_EQUAL_STRING("littlefs_in_place", target->name);
    TEST_ASSERT_EQUAL(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK, target->create(test_device, &adapter));
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK, target->format_and_mount(adapter));
    struct kv_store store = target->as_store(adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.put(store.context, key, sizeof(key), value, sizeof(value)));
    /* As in the in-place test: the key's name is written once, by the create commit (lfs.c lines
     * 3125 to 3128), and no staging name is written. */
    TEST_ASSERT_EQUAL_UINT(1U, flash_image_occurrences("ka55a"));
    TEST_ASSERT_EQUAL_UINT(0U, flash_image_occurrences("ta55a"));
    target->destroy(adapter);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_in_place_put_names_the_key_file_and_writes_no_staging_file);
    RUN_TEST(test_staged_put_leaves_the_staging_name_in_flash);
    RUN_TEST(test_create_with_a_put_mode_outside_the_enumeration_is_rejected);
    RUN_TEST(test_in_place_scan_target_puts_in_place);
    RUN_TEST(test_format_mount_put_get_delete_and_remount);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_get_accepts_a_null_buffer_only_with_a_zero_capacity);
    RUN_TEST(test_store_calls_refuse_a_null_adapter);
    RUN_TEST(test_key_too_long_for_littlefs_name_is_rejected);
    RUN_TEST(test_empty_value_is_rejected_and_stores_no_key);
    RUN_TEST(test_value_beyond_the_value_limit_is_rejected);
    RUN_TEST(test_geometry_must_match_the_flash_device);
    RUN_TEST(test_weak_sector_writes_use_the_supplied_choice_driver);
    RUN_TEST(test_key_length_bounds_are_the_name_limit);
    RUN_TEST(test_value_length_bounds_are_the_value_limit);
    RUN_TEST(test_geometry_fields_have_their_own_limits);
    RUN_TEST(test_create_refuses_null_arguments);
    RUN_TEST(test_mount_reports_already_mounted_when_the_store_is_mounted);
    RUN_TEST(test_mount_of_a_blank_device_reports_littlefs_error);
    RUN_TEST(test_put_into_a_full_filesystem_reports_no_space);
    RUN_TEST(test_put_cut_by_a_power_cut_reports_io_error);
    RUN_TEST(test_seeded_workloads_match_reference_and_erase_sectors);
    RUN_TEST(test_seeded_workloads_match_reference_on_the_four_byte_program_unit);
    return UNITY_END();
}
