#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <littlefs_kv/littlefs_kv.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"

static struct fsim_device *test_device;
static struct lfs_kv *test_adapter;
static struct ref_model *test_model;
static struct wl_operation *test_operations;
static struct choice_driver *test_erase_choices;
static struct choice_driver *test_write_choices;
static uint32_t *test_erase_values;
static uint32_t *test_write_values;

void setUp(void)
{
}

void tearDown(void)
{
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
                                           .read_unit_bytes = 16U,
                                           .program_unit_bytes = 16U};
    return fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device);
}

static enum lfs_kv_status create_format_test_store(void)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                             .block_count = 32U,
                                             .read_size_bytes = 16U,
                                             .program_size_bytes = 16U};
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

static void test_weak_sector_writes_use_the_supplied_choice_driver(void)
{
    static const uint8_t key[] = {0x0AU};
    static const uint8_t value[] = {0xF0U, 0x0FU};
    const size_t erase_choice_count = 4096U * 8U;
    const size_t write_choice_count = 65536U;
    test_erase_values = malloc(erase_choice_count * sizeof(*test_erase_values));
    test_write_values = malloc(write_choice_count * sizeof(*test_write_values));
    struct fsim_stats stats = {0U, 0U};
    uint8_t observed[sizeof(value)] = {0U};
    size_t observed_length = 0U;
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;

    TEST_ASSERT_NOT_NULL(test_erase_values);
    TEST_ASSERT_NOT_NULL(test_write_values);
    for (size_t index = 0U; index < erase_choice_count; ++index) {
        test_erase_values[index] = 1U;
    }
    for (size_t index = 0U; index < write_choice_count; ++index) {
        test_write_values[index] = 1U;
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    lfs_kv_destroy(test_adapter);
    test_adapter = NULL;
    for (size_t sector = 0U; sector < 32U; ++sector) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
        TEST_ASSERT_EQUAL_INT(
            CHOICE_STATUS_OK,
            choice_create_replay(test_erase_values, erase_choice_count, &test_erase_choices));
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_device_arm_torn_erase(test_device, stats.operation_count + 1U,
                                                         sector, test_erase_choices));
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(test_device, sector));
        choice_driver_destroy(test_erase_choices);
        test_erase_choices = NULL;
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    }
    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(test_write_values, write_choice_count, &test_write_choices));
    const struct lfs_kv_geometry geometry = {.block_size_bytes = 4096U,
                                             .block_count = 32U,
                                             .read_size_bytes = 16U,
                                             .program_size_bytes = 16U};
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_create(test_device, &geometry, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_choice_driver(test_device, test_write_choices));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_mount(test_adapter));
    store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), observed,
                                                  sizeof(observed), &observed_length));
    TEST_ASSERT_EQUAL_UINT32(sizeof(value), observed_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, observed, sizeof(value));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(test_write_choices, &recorded, &recorded_count));
    TEST_ASSERT_NOT_NULL(recorded);
    TEST_ASSERT_TRUE(recorded_count > 0U);
}

static void test_ten_thousand_seeded_operations_match_reference_after_each_step(void)
{
    const size_t operation_count = 10000U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK,
                          ref_model_create(24U, WL_KEY_BYTES, WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_count * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(UINT64_C(0x7A11CE), 24U, test_operations, operation_count));
    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    workload.store = &store;
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_count));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_mount_put_get_delete_and_remount);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_store_calls_refuse_a_null_adapter);
    RUN_TEST(test_key_too_long_for_littlefs_name_is_rejected);
    RUN_TEST(test_empty_value_is_rejected_and_stores_no_key);
    RUN_TEST(test_value_beyond_the_value_limit_is_rejected);
    RUN_TEST(test_geometry_must_match_the_flash_device);
    RUN_TEST(test_weak_sector_writes_use_the_supplied_choice_driver);
    RUN_TEST(test_ten_thousand_seeded_operations_match_reference_after_each_step);
    return UNITY_END();
}
