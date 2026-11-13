/* Statuses that no test returns: NO_MEMORY, from the host allocation of the adapter in
 * flashkv_kv_create. An allocation failure in a host module, which no input reaches. */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashkv_kv/flashkv_kv.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"
#include "engine_fixture.h"
#include "inexact_assertions.h"

/* The seeded workloads: keys of the reference model, and operations per session before a reopen. */
#define SEEDED_KEY_COUNT              24U
#define SEEDED_OPERATIONS_PER_SESSION 1000U

static struct fsim_device *test_device;
static struct flashkv_kv *test_adapter;
static struct ref_model *test_model;
static struct wl_operation *test_operations;
static struct choice_driver *test_choices;
static uint32_t test_program_unit_bytes = 1U;
static uint64_t test_program_count = 0U;
static uint64_t test_misaligned_program_count = 0U;

/* Counts the programs of the device and those that do not start and end on a multiple of the
 * program unit of the test. */
static void count_program_alignment(void *context, uint64_t operation_index,
                                    enum fsim_trace_operation operation, uint64_t address_bytes,
                                    uint64_t length_bytes)
{
    (void)context;
    (void)operation_index;
    if (operation == FSIM_TRACE_OPERATION_PROGRAM) {
        ++test_program_count;
        if (address_bytes % test_program_unit_bytes != 0U ||
            length_bytes % test_program_unit_bytes != 0U) {
            ++test_misaligned_program_count;
        }
    }
}

void setUp(void)
{
}

void tearDown(void)
{
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    flashkv_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
    test_program_unit_bytes = 1U;
    test_program_count = 0U;
    test_misaligned_program_count = 0U;
}

/* The common comparison geometry: 16 sectors of 4096 bytes, read one byte at a time and programmed
 * in units of test_program_unit_bytes, which is one byte unless a test sets it. */
static void create_unformatted_store(void)
{
    test_program_count = 0U;
    test_misaligned_program_count = 0U;
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = test_program_unit_bytes};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              test_device, count_program_alignment, NULL));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_create(test_device, &test_adapter));
}

static void create_formatted_store(void)
{
    create_unformatted_store();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_format(test_adapter));
}

static uint64_t operation_count(void)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    return stats.operation_count;
}

/* Reads the erase count of each of the 16 sectors of the comparison geometry into counts. */
static void read_sector_erase_counts(uint64_t *counts)
{
    for (size_t sector = 0U; sector < FIXTURE_SECTOR_COUNT; ++sector) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_get_erase_count(test_device, sector, &counts[sector]));
    }
}

/* Checks that each sector was erased expected[sector] times since counts_before was read. */
static void expect_sector_erases_since(const uint64_t *counts_before, const uint64_t *expected)
{
    uint64_t counts_after[FIXTURE_SECTOR_COUNT] = {0U};

    read_sector_erase_counts(counts_after);
    for (size_t sector = 0U; sector < FIXTURE_SECTOR_COUNT; ++sector) {
        counts_after[sector] -= counts_before[sector];
    }
    TEST_ASSERT_EQUAL_UINT64_ARRAY(expected, counts_after, FIXTURE_SECTOR_COUNT);
}

static void test_format_put_get_and_remove_round_trip(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    uint8_t output[3] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(3U, output_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 3U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
}

/* A value that does not fit leaves the output buffer and the length unchanged. */
static void test_get_too_small_preserves_output(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    uint8_t output[2] = {0xAAU, 0xBBU};
    size_t output_length = 7U;

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_BUFFER_TOO_SMALL,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0xAAU, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xBBU, output[1]);
}

/* A get that finds no key leaves the output buffer and the length unchanged. */
static void test_get_of_an_absent_key_preserves_output(void)
{
    static const uint8_t key[] = {0x6BU};
    uint8_t output[2] = {0xAAU, 0xBBU};
    size_t output_length = 7U;

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0xAAU, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xBBU, output[1]);
}

static void test_store_calls_refuse_a_null_adapter(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = flashkv_kv_as_store(NULL);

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

/* A NULL key or value, or a NULL length output, is refused, and the store keeps its contents. */
static void test_null_keys_values_and_length_outputs_are_refused(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, NULL, 1U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), NULL, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.get(store.context, NULL, 1U, output,
                                                                sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, key, sizeof(key), output, sizeof(output), NULL));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.remove(store.context, NULL, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

static void test_empty_value_is_rejected_and_stores_no_key(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* Keys of 1 to 16 bytes are accepted. A key of 0 or 17 bytes is refused as INVALID_ARGUMENT, and
 * the key of 16 bytes is read back whole. */
static void test_key_length_bounds_are_the_engine_limits(void)
{
    uint8_t key[17];
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    for (size_t index = 0U; index < sizeof(key); ++index) {
        key[index] = (uint8_t)(0x40U + index);
    }
    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, 0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, 1U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, key, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, 16U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, 17U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.get(store.context, key, 16U, output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(1U, output_length);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.get(store.context, key, 17U, output,
                                                                sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.remove(store.context, key, 0U));
}

/* Values of 1 to 64 bytes are accepted and read back whole. A value of 65 bytes is refused as
 * INVALID_ARGUMENT, and its key stays absent. A capacity of 63 bytes is too small for 64. */
static void test_value_length_bounds_are_the_engine_limits(void)
{
    static const uint8_t key[] = {0x6BU};
    uint8_t value[65];
    uint8_t output[64] = {0U};
    size_t output_length = 0U;

    for (size_t index = 0U; index < sizeof(value); ++index) {
        value[index] = (uint8_t)(index + 1U);
    }
    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, 65U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, sizeof(key), value, 64U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, key, sizeof(key), output, 63U, &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(64U, output_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 64U);
}

/* The engine holds at most 32 keys. A 33rd key is refused as NO_SPACE and stores nothing. */
static void test_a_key_beyond_the_engine_limit_is_no_space(void)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    uint8_t output[WL_VALUE_BYTES];
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    for (uint32_t key_id = 0U; key_id < 32U; ++key_id) {
        TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(key_id, key));
        TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id, 1U, value));
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                              store.put(store.context, key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(32U, key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(32U, 1U, value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* A store that was never formatted or mounted is not open, so every call reports IO_ERROR. */
static void test_a_store_that_is_not_open_reports_io_error(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_unformatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.get(store.context, key, sizeof(key), output,
                                                        sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.remove(store.context, key, sizeof(key)));
}

/* Formats a flash of `sector_count` sectors of 4096 bytes and returns the status of the format. */
static enum flashkv_kv_status format_with_sector_count(size_t sector_count)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = sector_count,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    struct fsim_device *device = NULL;
    struct flashkv_kv *adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_create(device, &adapter));
    const enum flashkv_kv_status status = flashkv_kv_format(adapter);
    flashkv_kv_destroy(adapter);
    fsim_device_destroy(device);
    return status;
}

/* The engine formats a flash of 4096-byte sectors of 5 to 64 sectors. It refuses fewer than five
 * sectors, which leave too few data sectors for a chain limit of 1, and 65 sectors, which are above
 * FKV_MAX_SECTORS; format reports ENGINE_ERROR for them. */
static void test_format_accepts_only_the_sector_counts_the_limits_allow(void)
{
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_ENGINE_ERROR, format_with_sector_count(2U));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_ENGINE_ERROR, format_with_sector_count(4U));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, format_with_sector_count(5U));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, format_with_sector_count(6U));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, format_with_sector_count(10U));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, format_with_sector_count(11U));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, format_with_sector_count(64U));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_ENGINE_ERROR, format_with_sector_count(65U));
}

/* `reopen` opens the store again without closing it, as after a power cut: acknowledged values
 * survive and removed keys stay absent. */
static void test_values_survive_reopen_and_removed_keys_stay_absent(void)
{
    static const uint8_t kept_key[] = {0x6BU};
    static const uint8_t removed_key[] = {0x72U};
    static const uint8_t value[] = {0x01U, 0x02U};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, kept_key, sizeof(kept_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, removed_key, sizeof(removed_key),
                                                  value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.remove(store.context, removed_key, sizeof(removed_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, kept_key, sizeof(kept_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 2U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.get(store.context, removed_key, sizeof(removed_key), output,
                                    sizeof(output), &output_length));
}

/* An update cut before its first program fails with IO_ERROR; `reopen` clears the interruption and
 * recovers the acknowledged value. */
static void test_reopen_after_a_power_cut_recovers_the_acknowledged_value(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t old_value[] = {0x01U};
    static const uint8_t new_value[] = {0x02U};
    static const uint32_t cut_before_the_operation[] = {0U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), old_value, sizeof(old_value)));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, operation_count() + 1U, test_choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key, sizeof(key), new_value, sizeof(new_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8(0x01U, output[0]);
}

/* Destroying the adapter does not close the store, so it writes no seal and touches no flash. */
static void test_destroy_writes_nothing_to_flash(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t value[] = {0x01U};

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    const uint64_t before = operation_count();
    flashkv_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_UINT64(before, operation_count());
}

/* A new adapter mounts the image that an earlier adapter wrote. */
static void test_mount_opens_the_image_of_an_earlier_adapter(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t value[] = {0x01U, 0x02U};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    flashkv_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_mount(test_adapter));
    store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 2U);
}

/* The engine reads byte ranges at any offset, so a device that reads 16 bytes at a time is
 * refused, and the output is cleared. */
static void test_create_refuses_a_device_that_does_not_read_single_bytes(void)
{
    const struct fsim_geometry wide_read = {.sector_size_bytes = 4096U,
                                            .sector_count = 16U,
                                            .read_unit_bytes = 16U,
                                            .program_unit_bytes = 16U};
    struct fsim_device *wide_device = NULL;

    create_formatted_store();
    struct flashkv_kv *adapter = test_adapter;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&wide_read, &fsim_profile_generic_nor, &wide_device));
    const enum flashkv_kv_status status = flashkv_kv_create(wide_device, &adapter);
    fsim_device_destroy(wide_device);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_INVALID_ARGUMENT, status);
    TEST_ASSERT_NULL(adapter);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_INVALID_ARGUMENT, flashkv_kv_create(NULL, &adapter));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_INVALID_ARGUMENT, flashkv_kv_format(NULL));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_INVALID_ARGUMENT, flashkv_kv_mount(NULL));
}

/* Runs the operations of the seeded workload in sessions of SEEDED_OPERATIONS_PER_SESSION, with a
 * reopen after each session, and checks the erases of each sector. */
static void run_sessions(size_t operation_total, const uint64_t *expected_sector_erases)
{
    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    workload.store = &store;
    uint64_t erases_before[FIXTURE_SECTOR_COUNT] = {0U};

    read_sector_erase_counts(erases_before);
    for (size_t first = 0U; first < operation_total; first += SEEDED_OPERATIONS_PER_SESSION) {
        TEST_ASSERT_TRUE(adapter_workload_run(&workload, &test_operations[first],
                                              SEEDED_OPERATIONS_PER_SESSION));
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    }
    expect_sector_erases_since(erases_before, expected_sector_erases);
}

/* Runs one seeded workload of `operation_total` operations, reopening the store after every session
 * of SEEDED_OPERATIONS_PER_SESSION operations, and releases everything it created. The reference
 * must match after every step. The workload must meet a get and a delete of an absent key, and the
 * sessions must erase each sector as expected_sector_erases says. */
static void run_seeded_workload(uint64_t seed, size_t operation_total, size_t expected_absent_gets,
                                size_t expected_absent_deletes, uint64_t expected_programs,
                                const uint64_t *expected_sector_erases)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;

    create_formatted_store();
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
    run_sessions(operation_total, expected_sector_erases);
    TEST_ASSERT_EQUAL_UINT64(expected_programs, test_program_count);
    TEST_ASSERT_EQUAL_UINT64(0U, test_misaligned_program_count);
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    flashkv_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Each allocation erases the next data sector in cyclic order over the 14 data sectors
 * (sector_allocation_next_free), so after the format allocation k erases data sector k mod 14.
 * Sectors 14 and 15 are the anchor sectors: they are erased only when an anchor sector switches,
 * which these runs do not reach. The first run pins 64 allocations, 4 * 14 + 8, so sectors 0 to 7
 * are erased 5 times and sectors 8 to 13 4 times. The second run pins 20 allocations, 14 + 6, so
 * sectors 0 to 5 are erased twice and sectors 6 to 13 once. The third run pins 21 allocations,
 * 14 + 7, so sectors 0 to 6 are erased twice and sectors 7 to 13 once.
 *
 * The programs of a run are counted per operation in the trace. A put of a new key, an overwrite
 * and a delete of a present key each program their record and commit slot, two words in most
 * operations, and some programs more (3, 5 or 6 in one operation). A reopen programs 4, a get
 * programs nothing, and the format programs one anchor record. Seed 0x7A11CE (10000 operations,
 * 10 reopens) programs 10,205: the format 1, the new puts 1,675 operations with 3,377 programs
 * (1,656 of 2, 16 of 3, 1 of 5 and 2 of 6), the overwrites 1,703 with 3,444 (1,680 of 2, 18 of 3
 * and 5 of 6), the deletes of present keys 1,661 with 3,343 (1,649 of 2, 9 of 3 and 3 of 6), and
 * the reopens 40. Seed 0x20261018 (3000 operations, 3 reopens) programs 3,049: the format 1, the
 * new puts 1,014, the overwrites 1,035, the deletes 987 and the reopens 12. Seed 0x20261019
 * programs 3,122: the format 1, the new puts 1,077, the overwrites 991, the deletes 1,041 and the
 * reopens 12. The four-byte runs of the same seeds program the same counts (see below). */
static void test_seeded_workloads_with_reopens_match_reference_and_erase_sectors(void)
{
    static const uint64_t erases_of_64[FIXTURE_SECTOR_COUNT] = {5U, 5U, 5U, 5U, 5U, 5U, 5U, 5U,
                                                                4U, 4U, 4U, 4U, 4U, 4U, 0U, 0U};
    static const uint64_t erases_of_20[FIXTURE_SECTOR_COUNT] = {2U, 2U, 2U, 2U, 2U, 2U, 1U, 1U,
                                                                1U, 1U, 1U, 1U, 1U, 1U, 0U, 0U};
    static const uint64_t erases_of_21[FIXTURE_SECTOR_COUNT] = {2U, 2U, 2U, 2U, 2U, 2U, 2U, 1U,
                                                                1U, 1U, 1U, 1U, 1U, 1U, 0U, 0U};

    run_seeded_workload(UINT64_C(0x7A11CE), 10000U, 1667U, 1673U, 10205U, erases_of_64);
    run_seeded_workload(UINT64_C(0x20261018), 3000U, 467U, 523U, 3049U, erases_of_20);
    run_seeded_workload(UINT64_C(0x20261019), 3000U, 481U, 477U, 3122U, erases_of_21);
}

/* Keys and values whose sizes are not multiples of four are stored on the 4-byte program unit: a
 * 3-byte key with a 5-byte value, and a 1-byte key with a 13-byte value. The records must round to
 * the unit, so every program starts and ends on a multiple of four, and both values read back after
 * a reopen. The 12 programs follow from the record layout: a record is a 12-byte header and its key
 * and value, so the first record is 20 bytes and the second 26, rounded to 28; each is written with
 * its 4-byte commit slot, 24 and 32 bytes. The format programs the 12-byte anchor record (1). The
 * first put lays out sector 0: its two 16-byte header words and the 12-byte anchor (3), then its
 * 24-byte record and one 16-byte word (2), and the second put its 32-byte record and one 16-byte
 * word (2). The reopen programs 4: the 16-byte header of sector 1, a 44-byte snapshot, its 16-byte
 * word and a second 12-byte anchor. */
static void test_programs_on_the_four_byte_unit_are_aligned_for_odd_key_and_value_sizes(void)
{
    static const uint8_t key_three[] = {0x61U, 0x62U, 0x63U};
    static const uint8_t value_five[] = {0x01U, 0x02U, 0x03U, 0x04U, 0x05U};
    static const uint8_t key_one[] = {0x64U};
    uint8_t value_thirteen[13];
    uint8_t output[16] = {0U};
    size_t output_length = 0U;

    memset(value_thirteen, 0x5AU, sizeof(value_thirteen));
    test_program_unit_bytes = 4U;
    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key_three, sizeof(key_three),
                                                  value_five, sizeof(value_five)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key_one, sizeof(key_one),
                                                  value_thirteen, sizeof(value_thirteen)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key_three, sizeof(key_three),
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value_five), output_length);
    TEST_ASSERT_EQUAL_MEMORY(value_five, output, sizeof(value_five));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key_one, sizeof(key_one), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value_thirteen), output_length);
    TEST_ASSERT_EQUAL_MEMORY(value_thirteen, output, sizeof(value_thirteen));
    TEST_ASSERT_EQUAL_UINT64(12U, test_program_count);
    TEST_ASSERT_EQUAL_UINT64(0U, test_misaligned_program_count);
}

/* The seeded workloads of the first test, on the comparison geometry with 4-byte program units. The
 * generator is the same, so the absent gets and deletes are the same counts; the erases are pinned
 * for this unit. A record is a 12-byte header, the key and the value: 32 bytes for the seeded
 * workload, which has 4-byte keys and 16-byte values. Every record is already a multiple of four,
 * so rounding to the four-byte unit changes no record size, and the trace of each seed on this unit
 * programs the same counts and erases the same sectors as on the one-byte unit. */
static void
test_seeded_workloads_on_the_four_byte_program_unit_match_reference_and_erase_sectors(void)
{
    static const uint64_t erases_of_64[FIXTURE_SECTOR_COUNT] = {5U, 5U, 5U, 5U, 5U, 5U, 5U, 5U,
                                                                4U, 4U, 4U, 4U, 4U, 4U, 0U, 0U};
    static const uint64_t erases_of_20[FIXTURE_SECTOR_COUNT] = {2U, 2U, 2U, 2U, 2U, 2U, 1U, 1U,
                                                                1U, 1U, 1U, 1U, 1U, 1U, 0U, 0U};
    static const uint64_t erases_of_21[FIXTURE_SECTOR_COUNT] = {2U, 2U, 2U, 2U, 2U, 2U, 2U, 1U,
                                                                1U, 1U, 1U, 1U, 1U, 1U, 0U, 0U};

    test_program_unit_bytes = 4U;
    run_seeded_workload(UINT64_C(0x7A11CE), 10000U, 1667U, 1673U, 10205U, erases_of_64);
    run_seeded_workload(UINT64_C(0x20261018), 3000U, 467U, 523U, 3049U, erases_of_20);
    run_seeded_workload(UINT64_C(0x20261019), 3000U, 481U, 477U, 3122U, erases_of_21);
}

/* The run keeps one session open over all 10,000 operations and pins 60 allocations, 4 * 14 + 4.
 * By the cycle described above, sectors 0 to 3 are erased 5 times and sectors 4 to 13 4 times. */
static void test_one_long_session_compacts_and_matches_the_reference(void)
{
    static const uint64_t expected_erases[FIXTURE_SECTOR_COUNT] = {5U, 5U, 5U, 5U, 4U, 4U, 4U, 4U,
                                                                   4U, 4U, 4U, 4U, 4U, 4U, 0U, 0U};
    const size_t operation_total = 10000U;
    uint64_t erases_before[FIXTURE_SECTOR_COUNT] = {0U};

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK, ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES,
                                                          WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_total * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_generate(UINT64_C(0x7A11CE), SEEDED_KEY_COUNT,
                                                    test_operations, operation_total));
    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    workload.store = &store;
    read_sector_erase_counts(erases_before);
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
    expect_sector_erases_since(erases_before, expected_erases);
}

/* No write of the engine builds a chain longer than its limit of 4, so a chain over all 16 sectors
 * is programmed by hand after the format: a snapshot of key k with sequence 1 in sector 0, and a
 * put of key k in each of sectors 1 to 15 with sequences 2 to 16, without a seal. The reopen must
 * write a snapshot, finds no free sector, and reports NO_SPACE. A new adapter that mounts the same
 * image reports ENGINE_ERROR. */
static void
test_reopen_and_mount_of_a_chain_over_every_sector_report_no_space_and_engine_error(void)
{
    static const uint8_t key_k[1] = {0x6BU};
    static const uint8_t value_k[1] = {0x31U};
    struct sector_image image;

    create_formatted_store();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_k, sizeof(value_k));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    for (uint32_t sector = 1U; sector < FIXTURE_SECTOR_COUNT; ++sector) {
        image_begin(&image, sector + 1U, false);
        image_put(&image, sector + 1U, key_k, sizeof(key_k), value_k, sizeof(value_k));
        image_commit(&image, sector + 1U, 1U);
        fixture_program_sector(test_device, sector, &image);
    }
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE, store.reopen(store.context));
    flashkv_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_ENGINE_ERROR, flashkv_kv_mount(test_adapter));
}

/* A NULL value buffer is valid only with a zero capacity. With a nonzero capacity the call is
 * refused before the engine reads anything; with a zero capacity it reports that the value does
 * not fit. Neither call changes the length output. */
static void test_get_accepts_a_null_buffer_only_with_a_zero_capacity(void)
{
    static const uint8_t key[] = {0x6BU};
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    size_t output_length = 7U;

    create_formatted_store();
    const struct kv_store store = flashkv_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, key, sizeof(key), NULL, 0U, &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, key, sizeof(key), NULL, 16U, &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_put_get_and_remove_round_trip);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_get_of_an_absent_key_preserves_output);
    RUN_TEST(test_get_accepts_a_null_buffer_only_with_a_zero_capacity);
    RUN_TEST(test_store_calls_refuse_a_null_adapter);
    RUN_TEST(test_null_keys_values_and_length_outputs_are_refused);
    RUN_TEST(test_empty_value_is_rejected_and_stores_no_key);
    RUN_TEST(test_key_length_bounds_are_the_engine_limits);
    RUN_TEST(test_value_length_bounds_are_the_engine_limits);
    RUN_TEST(test_a_key_beyond_the_engine_limit_is_no_space);
    RUN_TEST(test_a_store_that_is_not_open_reports_io_error);
    RUN_TEST(test_format_accepts_only_the_sector_counts_the_limits_allow);
    RUN_TEST(test_values_survive_reopen_and_removed_keys_stay_absent);
    RUN_TEST(test_reopen_after_a_power_cut_recovers_the_acknowledged_value);
    RUN_TEST(test_destroy_writes_nothing_to_flash);
    RUN_TEST(test_mount_opens_the_image_of_an_earlier_adapter);
    RUN_TEST(test_create_refuses_a_device_that_does_not_read_single_bytes);
    RUN_TEST(test_seeded_workloads_with_reopens_match_reference_and_erase_sectors);
    RUN_TEST(test_seeded_workloads_on_the_four_byte_program_unit_match_reference_and_erase_sectors);
    RUN_TEST(test_programs_on_the_four_byte_unit_are_aligned_for_odd_key_and_value_sizes);
    RUN_TEST(test_one_long_session_compacts_and_matches_the_reference);
    RUN_TEST(test_reopen_and_mount_of_a_chain_over_every_sector_report_no_space_and_engine_error);
    return UNITY_END();
}
