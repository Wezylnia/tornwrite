/* Statuses that no test returns: NO_MEMORY, from the host allocation of the adapter in
 * zephyr_nvs_kv_create. LIBRARY_ERROR from zephyr_nvs_kv_mount: no test makes the library's mount
 * fail. INVALID_ARGUMENT from zephyr_nvs_kv_create for a device of more than 65,535 sectors, which
 * the tests do not build.
 *
 * The read limit of the 8 sectors of 256 bytes is pinned from below by the 160-byte and 192-byte
 * values. Read limits from 193 to 224 bytes give the same results through the store: NVS refuses a
 * data write above 192 bytes on that layout, so every stored value is at most 192 bytes, and a read
 * of up to 224 bytes returns each stored value in full. */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>
#include <zephyr_nvs_kv/flash_device.h>
#include <zephyr_nvs_kv/zephyr_nvs_kv.h>

#include "adapter_workload.h"
#include "inexact_assertions.h"

static struct fsim_device *test_device;
static struct zephyr_nvs_kv *test_adapter;
static struct ref_model *test_model;
static struct wl_operation *test_operations;
static struct choice_driver *test_choices;

/* Key 0x6B as the four-byte little-endian id that the adapter reads. */
static const uint8_t test_key[] = {0x6BU, 0x00U, 0x00U, 0x00U};

void setUp(void)
{
}

void tearDown(void)
{
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    zephyr_nvs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
}

/* Creates and formats a store on a device of `geometry`. */
static void create_formatted_store_on(const struct fsim_geometry *geometry)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK,
                          zephyr_nvs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK, zephyr_nvs_kv_format(test_adapter));
}

/* The common comparison geometry: 16 sectors of 4096 bytes, programmed one byte at a time. */
static void create_formatted_store(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    create_formatted_store_on(&geometry);
}

static uint64_t operation_count(void)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    return stats.operation_count;
}

static void test_format_put_get_and_remove_round_trip(void)
{
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    uint8_t output[3] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(3U, output_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 3U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
}

/* A value that does not fit leaves the output buffer and the length unchanged. */
static void test_get_too_small_preserves_output(void)
{
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    uint8_t output[2] = {0xAAU, 0xBBU};
    size_t output_length = 7U;

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, test_key, sizeof(test_key), output,
                                    sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0xAAU, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xBBU, output[1]);
}

static void test_store_calls_refuse_a_null_adapter(void)
{
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = zephyr_nvs_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, test_key, sizeof(test_key), output,
                                    sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.reopen(store.context));
}

static void test_empty_value_is_rejected_and_stores_no_key(void)
{
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, test_key, sizeof(test_key), value, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         output, sizeof(output), &output_length));
}

/* A key is four bytes naming an id below 0xFFFF; other lengths, the reserved id and larger numbers
 * are refused. A value longer than the adapter's buffer is refused too. */
static void test_keys_must_name_an_id_and_values_fit_the_buffer(void)
{
    static const uint8_t short_key[] = {0x6BU};
    static const uint8_t reserved_key[] = {0xFFU, 0xFFU, 0x00U, 0x00U};
    static const uint8_t large_key[] = {0x00U, 0x00U, 0x01U, 0x00U};
    static const uint8_t highest_key[] = {0xFEU, 0xFFU, 0x00U, 0x00U};
    static const uint8_t value[] = {0x01U};
    static uint8_t long_value[257];

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, short_key, sizeof(short_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, reserved_key, sizeof(reserved_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, large_key, sizeof(large_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, highest_key, sizeof(highest_key),
                                                  value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, test_key, sizeof(test_key), long_value, 256U));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, test_key, sizeof(test_key), long_value, sizeof(long_value)));
}

/* `reopen` mounts NVS again: written values survive and removed keys stay absent. */
static void test_values_survive_reopen_and_removed_keys_stay_absent(void)
{
    static const uint8_t removed_key[] = {0x72U, 0x00U, 0x00U, 0x00U};
    static const uint8_t value[] = {0x01U, 0x02U};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, removed_key, sizeof(removed_key),
                                                  value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.remove(store.context, removed_key, sizeof(removed_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 2U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.get(store.context, removed_key, sizeof(removed_key), output,
                                    sizeof(output), &output_length));
}

/* An update cut before its first program fails with IO_ERROR; `reopen` clears the interruption and
 * recovers the written value. */
static void test_reopen_after_a_power_cut_recovers_the_written_value(void)
{
    static const uint8_t old_value[] = {0x01U};
    static const uint8_t new_value[] = {0x02U};
    static const uint32_t cut_before_the_operation[] = {0U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  old_value, sizeof(old_value)));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, operation_count() + 1U, test_choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.put(store.context, test_key, sizeof(test_key),
                                                        new_value, sizeof(new_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8(0x01U, output[0]);
}

/* A new adapter mounts the image that an earlier adapter wrote, and destroying an adapter touches
 * no flash. */
static void test_mount_opens_the_image_of_an_earlier_adapter(void)
{
    static const uint8_t value[] = {0x01U, 0x02U};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    const uint64_t before = operation_count();
    zephyr_nvs_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_UINT64(before, operation_count());
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK,
                          zephyr_nvs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK, zephyr_nvs_kv_mount(test_adapter));
    store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 2U);
}

/* NVS reads byte ranges at any offset, so a device that reads 16 bytes at a time is refused, and
 * the output is cleared. */
static void test_create_refuses_a_device_that_does_not_read_single_bytes(void)
{
    const struct fsim_geometry wide_read = {.sector_size_bytes = 4096U,
                                            .sector_count = 16U,
                                            .read_unit_bytes = 16U,
                                            .program_unit_bytes = 16U};
    struct fsim_device *wide_device = NULL;

    create_formatted_store();
    struct zephyr_nvs_kv *adapter = test_adapter;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&wide_read, &fsim_profile_generic_nor, &wide_device));
    const enum zephyr_nvs_kv_status status = zephyr_nvs_kv_create(wide_device, &adapter);
    fsim_device_destroy(wide_device);
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT, status);
    TEST_ASSERT_NULL(adapter);
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT,
                          zephyr_nvs_kv_create(NULL, &adapter));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT, zephyr_nvs_kv_format(NULL));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT, zephyr_nvs_kv_mount(NULL));
}

/* Ids of the NVS keys: four bytes, little-endian, with the id in the low bytes. */
static void fill_id_key(uint32_t id, uint8_t key[4])
{
    key[0] = (uint8_t)id;
    key[1] = (uint8_t)(id >> 8U);
    key[2] = (uint8_t)(id >> 16U);
    key[3] = (uint8_t)(id >> 24U);
}

/* A key of zero, three or five bytes is refused, because a key is four bytes. Id 0 is the smallest
 * id and is read back. */
static void test_key_length_and_smallest_id_bounds(void)
{
    static const uint8_t zero_id_key[] = {0x00U, 0x00U, 0x00U, 0x00U};
    static const uint8_t five_bytes[] = {0x6BU, 0x00U, 0x00U, 0x00U, 0x00U};
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, test_key, 0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, test_key, 3U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, five_bytes, sizeof(five_bytes), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, zero_id_key, sizeof(zero_id_key),
                                                  value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, zero_id_key, sizeof(zero_id_key),
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(1U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x01U, output[0]);
}

/* The longest value is read back at its own length; a capacity one below it is too small. */
static void test_capacity_of_the_longest_value_is_its_length(void)
{
    uint8_t value[ZEPHYR_NVS_KV_MAX_VALUE_BYTES];
    uint8_t output[ZEPHYR_NVS_KV_MAX_VALUE_BYTES];
    size_t output_length = 7U;

    for (size_t index = 0U; index < sizeof(value); ++index) {
        value[index] = (uint8_t)(index + 1U);
    }
    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, test_key, sizeof(test_key), output,
                                    ZEPHYR_NVS_KV_MAX_VALUE_BYTES - 1U, &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(ZEPHYR_NVS_KV_MAX_VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, ZEPHYR_NVS_KV_MAX_VALUE_BYTES);
}

/* A NULL key or value, a NULL length output, and a NULL key to remove are each refused. */
static void test_null_keys_values_and_length_outputs_are_refused(void)
{
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, NULL, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, test_key, sizeof(test_key), NULL, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, NULL, sizeof(test_key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, test_key, sizeof(test_key), output, sizeof(output), NULL));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, NULL, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         output, sizeof(output), &output_length));
}

/* Puts distinct ids with values of the longest length until NVS refuses one with NO_SPACE. The
 * refused id stays absent, and the last stored id still reads back its value. */
static void test_put_into_a_full_store_reports_no_space(void)
{
    uint8_t key[4];
    uint8_t value[ZEPHYR_NVS_KV_MAX_VALUE_BYTES];
    uint8_t output[ZEPHYR_NVS_KV_MAX_VALUE_BYTES];
    size_t output_length = 0U;
    uint32_t stored = 0U;
    bool refused = false;

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    for (uint32_t index = 0U; index < 2000U && !refused; ++index) {
        fill_id_key(index, key);
        memset(value, (int)(index & 0xFFU), sizeof(value));
        const enum kv_status status =
            store.put(store.context, key, sizeof(key), value, sizeof(value));
        refused = status == KV_STATUS_NO_SPACE;
        if (!refused) {
            TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, status);
            stored = index + 1U;
        }
    }
    TEST_ASSERT_TRUE(refused);
    /* The store takes 225 keys of this size on this layout before the first NO_SPACE. */
    TEST_ASSERT_EQUAL_UINT32(225U, stored);
    fill_id_key(stored - 1U, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(ZEPHYR_NVS_KV_MAX_VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_HEX8((uint8_t)((stored - 1U) & 0xFFU), output[0]);
    fill_id_key(stored, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* A power cut during the erase of the first sector makes the format fail with LIBRARY_ERROR. */
static void test_format_reports_library_error_when_an_erase_is_cut(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    struct fsim_stats stats = {0U, 0U};

    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK,
                          zephyr_nvs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(test_device, stats.operation_count + 1U, test_choices));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_LIBRARY_ERROR, zephyr_nvs_kv_format(test_adapter));
}

/* The seeded workloads: keys of the reference model, and the sectors of the comparison geometry. */
#define SEEDED_KEY_COUNT    24U
#define SEEDED_SECTOR_COUNT 16U

/* The sum of the erase counts of the first `sector_count` sectors of the device. */
static uint64_t total_erase_count(size_t sector_count)
{
    uint64_t total = 0U;
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, sector_count, &total));
    return total;
}

/* Generates the seeded workload of `operation_total` operations into `test_operations`, and counts
 * the gets and the deletes of an absent key in it. The workload must meet both. */
static void generate_seeded_operations(uint64_t seed, size_t operation_total,
                                       size_t *absent_gets_out, size_t *absent_deletes_out)
{
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(seed, SEEDED_KEY_COUNT, test_operations, operation_total));
    TEST_ASSERT_TRUE(adapter_count_absent_operations(
        test_operations, operation_total, SEEDED_KEY_COUNT, absent_gets_out, absent_deletes_out));
}

/* Runs one seeded workload of `operation_total` operations, checked against the reference model
 * after every step. The workload must meet a get and a delete of an absent key, and it must erase a
 * sector: NVS garbage-collects a full sector. Releases everything it created. */
static void run_seeded_workload(uint64_t seed, size_t operation_total, size_t expected_absent_gets,
                                size_t expected_absent_deletes, uint64_t expected_erases)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK, ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES,
                                                          WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_total * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    generate_seeded_operations(seed, operation_total, &absent_gets, &absent_deletes);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_gets, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_deletes, absent_deletes);

    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    workload.store = &store;
    const uint64_t erases_before = total_erase_count(SEEDED_SECTOR_COUNT);
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
    TEST_ASSERT_EQUAL_UINT64(expected_erases,
                             total_erase_count(SEEDED_SECTOR_COUNT) - erases_before);

    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    zephyr_nvs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Three seeds from a fixed list. The first runs 10,000 operations and the others 3,000 each. When
 * the write sector fills, NVS moves on, and nvs_gc moves the live entries of the sector after the
 * new write sector and erases it, in ring order from sector 2. The workloads program 94,728, 28,336
 * and 28,800 bytes, so they erase one sector for each full 4,096 bytes: 23 (sectors 2 to 15, 0, 1,
 * then 2 to 8), 6 (2 to 7) and 7 (2 to 8), as the traces show. The absent counts come from the
 * generator that docs/record-schema.md describes and a model in which a put makes its key present
 * and a delete absent, computed outside the code under test. */
static void test_seeded_workloads_match_reference_and_erase_sectors(void)
{
    run_seeded_workload(UINT64_C(0x7A11CE), 10000U, 1667U, 1673U, 23U);
    run_seeded_workload(UINT64_C(0x20261018), 3000U, 467U, 523U, 6U);
    run_seeded_workload(UINT64_C(0x20261019), 3000U, 481U, 477U, 7U);
}

/* The geometry of the seeded workloads besides the comparison geometry: 16 sectors of 4096 bytes
 * with 4-byte program units. */
static const struct fsim_geometry seeded_word_program_geometry = {.sector_size_bytes = 4096U,
                                                                  .sector_count = 16U,
                                                                  .read_unit_bytes = 1U,
                                                                  .program_unit_bytes = 4U};

/* Runs one seeded workload of `operation_total` operations on a fresh store of `geometry`, checked
 * against the reference model after every step. The workload must meet a get and a delete of an
 * absent key, and it must erase a sector. Releases everything it created. */
static void run_seeded_workload_on_geometry(const struct fsim_geometry *geometry, uint64_t seed,
                                            size_t operation_total, size_t expected_absent_gets,
                                            size_t expected_absent_deletes)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;

    create_formatted_store_on(geometry);
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK, ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES,
                                                          WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_total * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    generate_seeded_operations(seed, operation_total, &absent_gets, &absent_deletes);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_gets, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_deletes, absent_deletes);

    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    workload.store = &store;
    const uint64_t erases_before = total_erase_count(geometry->sector_count);
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
    ASSERT_CLASS_REACHED(total_erase_count(geometry->sector_count) - erases_before);

    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    zephyr_nvs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* The seeded workloads of the comparison seeds, 3,000 operations each, on the word-program
 * geometry. The absent counts of the first two seeds are those of the test above: the generator
 * gives the same operations on every geometry. */
static void test_seeded_workloads_on_the_word_program_geometry(void)
{
    run_seeded_workload_on_geometry(&seeded_word_program_geometry, UINT64_C(0x20261018), 3000U,
                                    467U, 523U);
    run_seeded_workload_on_geometry(&seeded_word_program_geometry, UINT64_C(0x20261019), 3000U,
                                    481U, 477U);
    run_seeded_workload_on_geometry(&seeded_word_program_geometry, UINT64_C(0x20261020), 3000U,
                                    505U, 524U);
}

/* A NULL value buffer is valid only with a zero capacity. With a nonzero capacity the call is
 * refused before the library reads anything; with a zero capacity it reports that the value does
 * not fit. Neither call changes the length output. */
static void test_get_accepts_a_null_buffer_only_with_a_zero_capacity(void)
{
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    size_t output_length = 7U;

    create_formatted_store();
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_BUFFER_TOO_SMALL,
        store.get(store.context, test_key, sizeof(test_key), NULL, 0U, &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, test_key, sizeof(test_key), NULL, 16U, &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
}

/* The flash driver takes the write block of the store from the program unit of the geometry, for
 * program units of one, four and sixteen bytes. */
static void test_flash_driver_takes_the_write_block_from_the_program_unit(void)
{
    const size_t program_units[] = {1U, 4U, 16U};
    for (size_t index = 0U; index < sizeof(program_units) / sizeof(program_units[0]); ++index) {
        const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                               .sector_count = 16U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = program_units[index]};
        struct device driver = {0};
        TEST_ASSERT_EQUAL_INT(
            FSIM_STATUS_OK, fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
        TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK,
                              zephyr_nvs_flash_device_init(test_device, &driver));
        TEST_ASSERT_EQUAL_UINT64(program_units[index], driver.parameters.write_block_size);
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

/* A value of this length is stored and read back in full on every layout of the tests, including
 * the 8 sectors of 256 bytes, where NVS refuses a read longer than 224 bytes
 * (subsys/kvss/nvs/nvs.c). */
#define READ_PIN_VALUE_BYTES 160U

/* The largest value that the 8 sectors of 256 bytes take: a data write above 192 bytes is refused,
 * which is the sector size less four entries of 16 bytes. */
#define READ_PIN_LARGEST_VALUE_BYTES 192U

static const struct fsim_geometry small_sector_geometry = {.sector_size_bytes = 256U,
                                                           .sector_count = 8U,
                                                           .read_unit_bytes = 1U,
                                                           .program_unit_bytes = 16U};

static void test_small_sector_store_reads_back_a_160_byte_value_in_full(void)
{
    uint8_t value[READ_PIN_VALUE_BYTES];
    uint8_t read_back[READ_PIN_VALUE_BYTES];
    size_t length = 0U;

    memset(value, 0x5A, sizeof(value));
    create_formatted_store_on(&small_sector_geometry);
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key),
                                                  read_back, sizeof(read_back), &length));
    TEST_ASSERT_EQUAL_UINT64(sizeof(value), length);
    TEST_ASSERT_EQUAL_MEMORY(value, read_back, sizeof(value));
}

static void test_small_sector_store_reads_back_a_192_byte_value_in_full(void)
{
    uint8_t value[READ_PIN_LARGEST_VALUE_BYTES];
    uint8_t read_back[READ_PIN_LARGEST_VALUE_BYTES];
    size_t length = 0U;

    memset(value, 0xA5, sizeof(value));
    create_formatted_store_on(&small_sector_geometry);
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key),
                                                  read_back, sizeof(read_back), &length));
    TEST_ASSERT_EQUAL_UINT64(sizeof(value), length);
    TEST_ASSERT_EQUAL_MEMORY(value, read_back, sizeof(value));
}

static void test_small_sector_store_reports_an_absent_key_as_not_found(void)
{
    static const uint8_t absent_key[] = {0x6CU, 0x00U, 0x00U, 0x00U};
    uint8_t read_back[READ_PIN_VALUE_BYTES];
    size_t length = 0U;

    create_formatted_store_on(&small_sector_geometry);
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.get(store.context, absent_key, sizeof(absent_key), read_back,
                                    sizeof(read_back), &length));
}

static void test_word_and_byte_program_layouts_keep_reads_of_a_160_byte_value(void)
{
    static const struct fsim_geometry byte_program_geometry = {.sector_size_bytes = 4096U,
                                                               .sector_count = 16U,
                                                               .read_unit_bytes = 1U,
                                                               .program_unit_bytes = 1U};
    const struct fsim_geometry *geometries[] = {&byte_program_geometry,
                                                &seeded_word_program_geometry};
    uint8_t value[READ_PIN_VALUE_BYTES];
    uint8_t read_back[READ_PIN_VALUE_BYTES];

    memset(value, 0x5A, sizeof(value));
    for (size_t index = 0U; index < sizeof(geometries) / sizeof(geometries[0]); ++index) {
        size_t length = 0U;
        create_formatted_store_on(geometries[index]);
        const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                      value, sizeof(value)));
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key),
                                                      read_back, sizeof(read_back), &length));
        TEST_ASSERT_EQUAL_UINT64(sizeof(value), length);
        TEST_ASSERT_EQUAL_MEMORY(value, read_back, sizeof(value));
        zephyr_nvs_kv_destroy(test_adapter);
        test_adapter = NULL;
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

/* The seeded workloads of the comparison seeds on the 8 sectors of 256 bytes with 16-byte program
 * units. The absent counts are those of the generator, the same on every geometry. Each value of
 * the workload is 16 bytes, below the 224-byte read limit of this layout, so each read returns the
 * value in full. */
static void test_seeded_workloads_on_the_small_sector_geometry(void)
{
    run_seeded_workload_on_geometry(&small_sector_geometry, UINT64_C(0x20261018), 3000U, 467U,
                                    523U);
    run_seeded_workload_on_geometry(&small_sector_geometry, UINT64_C(0x20261019), 3000U, 481U,
                                    477U);
    run_seeded_workload_on_geometry(&small_sector_geometry, UINT64_C(0x20261020), 3000U, 505U,
                                    524U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_put_get_and_remove_round_trip);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_get_accepts_a_null_buffer_only_with_a_zero_capacity);
    RUN_TEST(test_store_calls_refuse_a_null_adapter);
    RUN_TEST(test_empty_value_is_rejected_and_stores_no_key);
    RUN_TEST(test_keys_must_name_an_id_and_values_fit_the_buffer);
    RUN_TEST(test_values_survive_reopen_and_removed_keys_stay_absent);
    RUN_TEST(test_reopen_after_a_power_cut_recovers_the_written_value);
    RUN_TEST(test_mount_opens_the_image_of_an_earlier_adapter);
    RUN_TEST(test_create_refuses_a_device_that_does_not_read_single_bytes);
    RUN_TEST(test_key_length_and_smallest_id_bounds);
    RUN_TEST(test_capacity_of_the_longest_value_is_its_length);
    RUN_TEST(test_null_keys_values_and_length_outputs_are_refused);
    RUN_TEST(test_put_into_a_full_store_reports_no_space);
    RUN_TEST(test_format_reports_library_error_when_an_erase_is_cut);
    RUN_TEST(test_seeded_workloads_match_reference_and_erase_sectors);
    RUN_TEST(test_seeded_workloads_on_the_word_program_geometry);
    RUN_TEST(test_flash_driver_takes_the_write_block_from_the_program_unit);
    RUN_TEST(test_small_sector_store_reads_back_a_160_byte_value_in_full);
    RUN_TEST(test_small_sector_store_reads_back_a_192_byte_value_in_full);
    RUN_TEST(test_small_sector_store_reports_an_absent_key_as_not_found);
    RUN_TEST(test_word_and_byte_program_layouts_keep_reads_of_a_160_byte_value);
    RUN_TEST(test_seeded_workloads_on_the_small_sector_geometry);
    return UNITY_END();
}
