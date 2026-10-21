#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>
#include <zephyr_nvs_kv/zephyr_nvs_kv.h>

#include "adapter_workload.h"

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

/* The common comparison geometry: 16 sectors of 4096 bytes, programmed one byte at a time. */
static void create_formatted_store(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK,
                          zephyr_nvs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK, zephyr_nvs_kv_format(test_adapter));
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

static void test_ten_thousand_seeded_operations_match_reference_after_each_step(void)
{
    const size_t operation_total = 10000U;

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK,
                          ref_model_create(24U, WL_KEY_BYTES, WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_total * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(UINT64_C(0x7A11CE), 24U, test_operations, operation_total));
    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    workload.store = &store;
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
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
    RUN_TEST(test_ten_thousand_seeded_operations_match_reference_after_each_step);
    return UNITY_END();
}
