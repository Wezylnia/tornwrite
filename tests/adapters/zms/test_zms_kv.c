/* Statuses that no test returns: NO_MEMORY, from the host allocation of the adapter in
 * zms_kv_create, and LIBRARY_ERROR from zms_kv_mount, since no test makes the library's mount fail.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>
#include <zms_kv/flash_device.h>
#include <zms_kv/zms_kv.h>

#include "adapter_workload.h"
#include "inexact_assertions.h"

static struct fsim_device *test_device;
static struct zms_kv *test_adapter;
static struct ref_model *test_model;
static struct wl_operation *test_operations;
static struct choice_driver *test_choices;

/* Key 0x6B as the four-byte little-endian id that the adapter reads. */
static const uint8_t test_key[] = {0x6BU, 0x00U, 0x00U, 0x00U};

#define SEEDED_KEY_COUNT    24U
#define SEEDED_SECTOR_COUNT 16U

/* Releases the store of the current test: the model, the operations, the choice driver, the adapter
 * and the device. A NULL pointer is skipped. */
static void release_store(void)
{
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
    zms_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

void setUp(void)
{
}

void tearDown(void)
{
    release_store();
}

/* The common comparison geometry: 16 sectors of 4096 bytes, programmed one byte at a time. */
static void create_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = SEEDED_SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
}

static void create_formatted_store(void)
{
    create_device();
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_format(test_adapter));
}

/* Creates and formats a store on a device of `geometry`. */
static void create_formatted_store_on(const struct fsim_geometry *geometry)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_format(test_adapter));
}

static uint64_t total_erase_count(size_t sector_count)
{
    uint64_t total = 0U;
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, sector_count, &total));
    return total;
}

static void test_format_put_get_and_remove_round_trip(void)
{
    const uint8_t value[3] = {0x61U, 0x62U, 0x63U};
    uint8_t out[sizeof(value)] = {0U};
    size_t length = 0U;
    struct kv_store store;

    create_formatted_store();
    store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, sizeof(value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.remove(store.context, test_key, sizeof(test_key)));
}

static void test_put_overwrites_the_value_of_the_key(void)
{
    const uint8_t first[3] = {0x61U, 0x62U, 0x63U};
    const uint8_t second[2] = {0x78U, 0x79U};
    uint8_t out[sizeof(first)] = {0U};
    size_t length = 0U;
    struct kv_store store;

    create_formatted_store();
    store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), first, sizeof(first)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), second, sizeof(second)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(sizeof(second), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(second, out, sizeof(second));
}

static void test_get_too_small_preserves_output(void)
{
    const uint8_t value[10] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U};
    uint8_t out[4] = {0xAAU, 0xAAU, 0xAAU, 0xAAU};
    size_t length = 0U;
    struct kv_store store;

    create_formatted_store();
    store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_BUFFER_TOO_SMALL,
        store.get(store.context, test_key, sizeof(test_key), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(((const uint8_t[]){0xAAU, 0xAAU, 0xAAU, 0xAAU}), out, sizeof(out));
    uint8_t one_short[sizeof(value) - 1U];
    uint8_t untouched[sizeof(value) - 1U];
    memset(one_short, 0xAA, sizeof(one_short));
    memset(untouched, 0xAA, sizeof(untouched));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, test_key, sizeof(test_key), one_short,
                                    sizeof(one_short), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(untouched, one_short, sizeof(one_short));
}

static void test_store_calls_refuse_a_null_adapter(void)
{
    const uint8_t value[1] = {0x01U};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    const struct kv_store store = zms_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, test_key, sizeof(test_key), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.reopen(store.context));
}

static void test_empty_value_is_rejected_and_stores_no_key(void)
{
    const uint8_t value[1] = {0x01U};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    struct kv_store store;

    create_formatted_store();
    store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, test_key, sizeof(test_key), value, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         out, sizeof(out), &length));
}

static void test_keys_must_be_four_bytes_and_not_the_reserved_id(void)
{
    const uint8_t value[1] = {0x01U};
    const uint8_t reserved[ZMS_KV_KEY_BYTES] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
    const uint8_t largest_id[ZMS_KV_KEY_BYTES] = {0xFEU, 0xFFU, 0xFFU, 0xFFU};
    struct kv_store store;

    create_formatted_store();
    store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, test_key, 3U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, reserved, sizeof(reserved), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, largest_id, sizeof(largest_id),
                                                  value, sizeof(value)));
}

static void test_longest_value_round_trips_and_one_byte_more_is_refused(void)
{
    uint8_t value[ZMS_KV_MAX_VALUE_BYTES + 1U];
    uint8_t out[ZMS_KV_MAX_VALUE_BYTES] = {0U};
    size_t length = 0U;
    struct kv_store store;

    for (size_t index = 0U; index < sizeof(value); ++index) {
        value[index] = (uint8_t)index;
    }
    create_formatted_store();
    store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value,
                                                  ZMS_KV_MAX_VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(ZMS_KV_MAX_VALUE_BYTES, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, ZMS_KV_MAX_VALUE_BYTES);
}

static void test_values_survive_a_new_adapter_on_the_same_flash(void)
{
    const uint8_t value[2] = {0x6FU, 0x6BU};
    uint8_t out[sizeof(value)] = {0U};
    size_t length = 0U;
    struct kv_store store;
    struct zms_kv *reopened = NULL;

    create_formatted_store();
    store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    zms_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &reopened));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_mount(reopened));
    store = zms_kv_as_store(reopened);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, sizeof(value));
    test_adapter = reopened;
}

static void test_reopen_callback_keeps_the_written_value(void)
{
    const uint8_t value[1] = {0x5AU};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    struct kv_store store;

    create_formatted_store();
    store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, sizeof(value));
}

static void test_create_refuses_a_device_that_does_not_read_single_bytes(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = SEEDED_SECTOR_COUNT,
                                           .read_unit_bytes = 4U,
                                           .program_unit_bytes = 4U};
    struct zms_kv *refused = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_INVALID_ARGUMENT, zms_kv_create(test_device, &refused));
    TEST_ASSERT_NULL(refused);
}

/* The keys and values of the full-store test: id `id` is its four-byte little-endian key, and each
 * value is 256 bytes of `id` modulo 256. */
static void fill_id_key(uint32_t id, uint8_t key[ZMS_KV_KEY_BYTES])
{
    for (size_t byte = 0U; byte < ZMS_KV_KEY_BYTES; ++byte) {
        key[byte] = (uint8_t)(id >> (byte * 8U));
    }
}

static void fill_value(uint32_t id, uint8_t value[ZMS_KV_MAX_VALUE_BYTES])
{
    memset(value, (int)(id & 0xFFU), ZMS_KV_MAX_VALUE_BYTES);
}

/* The full-store test stops after this many puts. The store refuses a put well before this count.
 */
#define FULL_STORE_ATTEMPT_LIMIT 2000U

/* Each put stores a new id until the store refuses one. The refusal is NO_SPACE, the refused id
 * stays absent, and the first and the last stored entries still read back their values. */
static void test_put_into_a_full_store_reports_no_space(void)
{
    uint8_t key[ZMS_KV_KEY_BYTES];
    uint8_t value[ZMS_KV_MAX_VALUE_BYTES];
    uint8_t output[ZMS_KV_MAX_VALUE_BYTES];
    size_t output_length = 0U;
    uint32_t stored = 0U;
    bool refused = false;

    create_formatted_store();
    const struct kv_store store = zms_kv_as_store(test_adapter);
    for (uint32_t id = 0U; id < FULL_STORE_ATTEMPT_LIMIT && !refused; ++id) {
        fill_id_key(id, key);
        fill_value(id, value);
        const enum kv_status status =
            store.put(store.context, key, sizeof(key), value, sizeof(value));
        refused = status == KV_STATUS_NO_SPACE;
        if (!refused) {
            TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, status);
            stored = id + 1U;
        }
    }
    TEST_ASSERT_TRUE(refused);
    ASSERT_CLASS_REACHED(stored);
    fill_id_key(0U, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(ZMS_KV_MAX_VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x00U, output[0]);
    fill_id_key(stored - 1U, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8((uint8_t)((stored - 1U) & 0xFFU), output[0]);
    fill_id_key(stored, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* A power cut before the first flash operation of a put makes the put return IO_ERROR. The put
 * stores nothing, and the entry stored before it reads back after the reopen. */
static void test_put_cut_before_its_first_operation_reports_io_error_and_keeps_earlier_entries(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    static const uint8_t earlier_value[] = {0x11U};
    static const uint8_t cut_key[] = {0x6DU, 0x00U, 0x00U, 0x00U};
    static const uint8_t cut_value[] = {0x22U};
    struct fsim_stats stats = {0U, 0U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  earlier_value, sizeof(earlier_value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(test_device, stats.operation_count + 1U, test_choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.put(store.context, cut_key, sizeof(cut_key),
                                                        cut_value, sizeof(cut_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, cut_key, sizeof(cut_key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(earlier_value, output, sizeof(earlier_value));
}

/* A power cut during the erase of the last sector makes the format fail with LIBRARY_ERROR; the
 * sectors before it are erased first. */
static void test_format_reports_library_error_when_an_erase_is_cut(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    struct fsim_stats stats = {0U, 0U};

    create_device();
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(test_device,
                                                    stats.operation_count + SEEDED_SECTOR_COUNT,
                                                    test_choices));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_LIBRARY_ERROR, zms_kv_format(test_adapter));
}

/* Three seeds from a fixed list. The first runs 10,000 operations and the others 3,000 each. The
 * absent counts are those of the generator, which every library shares. The workload checks each
 * result against the reference model, and the first seed must erase a sector: ZMS moves to the next
 * sector when the active one is full, and erases the sector it takes. */
static void run_seeded_workload_on(const struct fsim_geometry *geometry, uint64_t seed,
                                   size_t operation_total, size_t expected_absent_gets,
                                   size_t expected_absent_deletes, bool must_erase)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;
    uint64_t erases_before = 0U;

    create_formatted_store_on(geometry);
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK, ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES,
                                                          WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_total * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(seed, SEEDED_KEY_COUNT, test_operations, operation_total));
    TEST_ASSERT_TRUE(adapter_count_absent_operations(
        test_operations, operation_total, SEEDED_KEY_COUNT, &absent_gets, &absent_deletes));
    TEST_ASSERT_EQUAL_UINT64(expected_absent_gets, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_deletes, absent_deletes);

    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = zms_kv_as_store(test_adapter);
    workload.store = &store;
    erases_before = total_erase_count(geometry->sector_count);
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
    if (must_erase) {
        ASSERT_CLASS_REACHED(total_erase_count(geometry->sector_count) - erases_before);
    }
    release_store();
}

/* The comparison geometry: 16 sectors of 4096 bytes, programmed one byte at a time. */
static const struct fsim_geometry seeded_comparison_geometry = {.sector_size_bytes = 4096U,
                                                                .sector_count = SEEDED_SECTOR_COUNT,
                                                                .read_unit_bytes = 1U,
                                                                .program_unit_bytes = 1U};

/* The two geometries of the scan target besides the comparison geometry: 16 sectors of 4096 bytes
 * with 4-byte program units, and 8 sectors of 256 bytes with 16-byte program units. */
static const struct fsim_geometry seeded_word_program_geometry = {.sector_size_bytes = 4096U,
                                                                  .sector_count = 16U,
                                                                  .read_unit_bytes = 1U,
                                                                  .program_unit_bytes = 4U};
static const struct fsim_geometry seeded_small_sector_geometry = {.sector_size_bytes = 256U,
                                                                  .sector_count = 8U,
                                                                  .read_unit_bytes = 1U,
                                                                  .program_unit_bytes = 16U};

/* Runs the seeded workload of `operation_total` operations on the comparison geometry. */
static void run_seeded_workload(uint64_t seed, size_t operation_total, size_t expected_absent_gets,
                                size_t expected_absent_deletes, bool must_erase)
{
    run_seeded_workload_on(&seeded_comparison_geometry, seed, operation_total, expected_absent_gets,
                           expected_absent_deletes, must_erase);
}

/* The seeded workloads of the comparison seeds, 3,000 operations each, on the two geometries
 * besides the comparison geometry. The absent counts of the first two seeds are those of the test
 * above: the generator gives the same operations on every geometry. Each run must erase a sector.
 */
static void test_seeded_workloads_on_the_word_program_and_small_sector_geometries(void)
{
    run_seeded_workload_on(&seeded_word_program_geometry, UINT64_C(0x20261018), 3000U, 467U, 523U,
                           true);
    run_seeded_workload_on(&seeded_word_program_geometry, UINT64_C(0x20261019), 3000U, 481U, 477U,
                           true);
    run_seeded_workload_on(&seeded_word_program_geometry, UINT64_C(0x20261020), 3000U, 505U, 524U,
                           true);
    run_seeded_workload_on(&seeded_small_sector_geometry, UINT64_C(0x20261018), 3000U, 467U, 523U,
                           true);
    run_seeded_workload_on(&seeded_small_sector_geometry, UINT64_C(0x20261019), 3000U, 481U, 477U,
                           true);
    run_seeded_workload_on(&seeded_small_sector_geometry, UINT64_C(0x20261020), 3000U, 505U, 524U,
                           true);
}

static void test_seeded_workloads_match_the_reference_model(void)
{
    run_seeded_workload(UINT64_C(0x7A11CE), 10000U, 1667U, 1673U, true);
    run_seeded_workload(UINT64_C(0x20261018), 3000U, 467U, 523U, false);
    run_seeded_workload(UINT64_C(0x20261019), 3000U, 481U, 477U, false);
}

/* The flash driver takes the write block of the store from the program unit of the geometry, for
 * program units of one, four and sixteen bytes. */
static void test_flash_driver_takes_the_write_block_from_the_program_unit(void)
{
    const size_t program_units[] = {1U, 4U, 16U};
    for (size_t index = 0U; index < sizeof(program_units) / sizeof(program_units[0]); ++index) {
        const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                               .sector_count = SEEDED_SECTOR_COUNT,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = program_units[index]};
        struct device driver = {0};
        TEST_ASSERT_EQUAL_INT(
            FSIM_STATUS_OK, fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
        TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_flash_device_init(test_device, &driver));
        TEST_ASSERT_EQUAL_UINT64(program_units[index], driver.parameters.write_block_size);
        release_store();
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_put_get_and_remove_round_trip);
    RUN_TEST(test_put_overwrites_the_value_of_the_key);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_store_calls_refuse_a_null_adapter);
    RUN_TEST(test_empty_value_is_rejected_and_stores_no_key);
    RUN_TEST(test_keys_must_be_four_bytes_and_not_the_reserved_id);
    RUN_TEST(test_longest_value_round_trips_and_one_byte_more_is_refused);
    RUN_TEST(test_values_survive_a_new_adapter_on_the_same_flash);
    RUN_TEST(test_reopen_callback_keeps_the_written_value);
    RUN_TEST(test_put_into_a_full_store_reports_no_space);
    RUN_TEST(test_put_cut_before_its_first_operation_reports_io_error_and_keeps_earlier_entries);
    RUN_TEST(test_format_reports_library_error_when_an_erase_is_cut);
    RUN_TEST(test_create_refuses_a_device_that_does_not_read_single_bytes);
    RUN_TEST(test_seeded_workloads_match_the_reference_model);
    RUN_TEST(test_seeded_workloads_on_the_word_program_and_small_sector_geometries);
    RUN_TEST(test_flash_driver_takes_the_write_block_from_the_program_unit);
    return UNITY_END();
}
