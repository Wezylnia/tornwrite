#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <littlefs_kv/littlefs_kv.h>
#include <oracle/oracle.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>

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

struct workload_test_context {
    const struct kv_store *store;
    struct ref_model *model;
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    uint8_t observed[WL_VALUE_BYTES];
    uint8_t expected[WL_VALUE_BYTES];
};

static bool apply_workload_put(struct workload_test_context *context,
                               const struct wl_operation *operation)
{
    if (wl_encode_value(operation->key_id, operation->generation, context->value) != WL_STATUS_OK) {
        return false;
    }
    return context->store->put(context->store->context, context->key, sizeof(context->key),
                               context->value, sizeof(context->value)) == KV_STATUS_OK &&
           ref_model_put(context->model, context->key, sizeof(context->key), context->value,
                         sizeof(context->value)) == REF_STATUS_OK;
}

static bool apply_workload_delete(struct workload_test_context *context)
{
    const enum kv_status actual =
        context->store->remove(context->store->context, context->key, sizeof(context->key));
    const enum ref_status expected =
        ref_model_delete(context->model, context->key, sizeof(context->key));
    return (expected == REF_STATUS_OK && actual == KV_STATUS_OK) ||
           (expected == REF_STATUS_NOT_FOUND && actual == KV_STATUS_NOT_FOUND);
}

static bool apply_workload_get(struct workload_test_context *context)
{
    size_t expected_length = 0U;
    size_t observed_length = 0U;
    const enum ref_status expected =
        ref_model_get(context->model, context->key, sizeof(context->key), context->expected,
                      sizeof(context->expected), &expected_length);
    const enum kv_status actual =
        context->store->get(context->store->context, context->key, sizeof(context->key),
                            context->observed, sizeof(context->observed), &observed_length);
    if (expected == REF_STATUS_NOT_FOUND) {
        return actual == KV_STATUS_NOT_FOUND;
    }
    return expected == REF_STATUS_OK && actual == KV_STATUS_OK &&
           expected_length == observed_length &&
           memcmp(context->expected, context->observed, expected_length) == 0;
}

static bool apply_workload_operation(struct workload_test_context *context,
                                     const struct wl_operation *operation)
{
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    if (wl_encode_key(operation->key_id, context->key) != WL_STATUS_OK ||
        ref_model_track_key(context->model, context->key, sizeof(context->key)) != REF_STATUS_OK) {
        return false;
    }
    if (operation->kind == WL_OPERATION_PUT) {
        return apply_workload_put(context, operation) &&
               oracle_check_committed_state(context->store, context->model, &result) ==
                   ORACLE_STATUS_OK;
    }
    if (operation->kind == WL_OPERATION_DELETE) {
        return apply_workload_delete(context) &&
               oracle_check_committed_state(context->store, context->model, &result) ==
                   ORACLE_STATUS_OK;
    }
    if (operation->kind == WL_OPERATION_GET) {
        return apply_workload_get(context) &&
               oracle_check_committed_state(context->store, context->model, &result) ==
                   ORACLE_STATUS_OK;
    }
    return false;
}

static bool apply_workload_sequence(struct workload_test_context *context,
                                    const struct wl_operation *operations, size_t operation_count)
{
    for (size_t index = 0U; index < operation_count; ++index) {
        if (!apply_workload_operation(context, &operations[index])) {
            return false;
        }
    }
    return true;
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
    struct workload_test_context context = {.model = test_model};
    const struct kv_store store = lfs_kv_as_store(test_adapter);
    context.store = &store;
    TEST_ASSERT_TRUE(apply_workload_sequence(&context, test_operations, operation_count));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_mount_put_get_delete_and_remount);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_key_too_long_for_littlefs_name_is_rejected);
    RUN_TEST(test_empty_value_is_rejected_and_stores_no_key);
    RUN_TEST(test_geometry_must_match_the_flash_device);
    RUN_TEST(test_weak_sector_writes_use_the_supplied_choice_driver);
    RUN_TEST(test_ten_thousand_seeded_operations_match_reference_after_each_step);
    return UNITY_END();
}
