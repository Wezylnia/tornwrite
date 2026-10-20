#include <stdbool.h>
#include <stdint.h>

#include <refmodel/refmodel.h>
#include <unity.h>

void setUp(void)
{
}
void tearDown(void)
{
}

static void test_create_rejects_zero_capacity(void)
{
    struct ref_model *model = (struct ref_model *)1;
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT, ref_model_create(0U, 4U, 8U, &model));
    TEST_ASSERT_NULL(model);
}

static void test_create_rejects_invalid_dimensions_and_clears_output(void)
{
    struct ref_model *model = (struct ref_model *)1;
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT, ref_model_create(1U, 0U, 1U, &model));
    TEST_ASSERT_NULL(model);
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT, ref_model_create(1U, 1U, 0U, &model));
    TEST_ASSERT_NULL(model);
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT, ref_model_create(1U, 1U, 1U, NULL));
}

static void test_create_rejects_size_overflow_before_allocation(void)
{
    struct ref_model *model = (struct ref_model *)1;
    TEST_ASSERT_EQUAL(REF_STATUS_COUNTER_OVERFLOW, ref_model_create(1U, SIZE_MAX, 1U, &model));
    TEST_ASSERT_NULL(model);
    TEST_ASSERT_EQUAL(REF_STATUS_COUNTER_OVERFLOW, ref_model_create(SIZE_MAX, 1U, 1U, &model));
    TEST_ASSERT_NULL(model);
}

static void test_mutators_reject_invalid_key_and_value_arguments(void)
{
    static const uint8_t key[] = {0x31U};
    static const uint8_t value[] = {0xA1U};
    struct ref_model *model = NULL;
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 1U, 1U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT,
                      ref_model_put(NULL, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT,
                      ref_model_put(model, NULL, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT,
                      ref_model_put(model, key, 0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT,
                      ref_model_put(model, key, sizeof(key), NULL, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT,
                      ref_model_put(model, key, sizeof(key), value, sizeof(value) + 1U));
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT,
                      ref_model_track_key(model, key, sizeof(key) + 1U));
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT, ref_model_delete(model, NULL, sizeof(key)));
    ref_model_destroy(model);
}

static void test_key_iteration_reports_range_and_buffer_errors(void)
{
    static const uint8_t key[] = {0x61U, 0x62U};
    static const uint8_t value[] = {0x71U};
    uint8_t output[] = {0xA5U, 0xA6U};
    size_t key_length = 77U;
    bool present = false;
    struct ref_model *model = NULL;
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 2U, 1U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_BUFFER_TOO_SMALL,
                      ref_model_key_at(model, 0U, NULL, 0U, &key_length, &present));
    TEST_ASSERT_EQUAL_UINT32(77U, key_length);
    TEST_ASSERT_FALSE(present);
    TEST_ASSERT_EQUAL(REF_STATUS_OUT_OF_RANGE,
                      ref_model_key_at(model, 1U, output, sizeof(output), &key_length, &present));
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT,
                      ref_model_key_at(model, 0U, NULL, sizeof(output), &key_length, &present));
    TEST_ASSERT_EQUAL(0U, ref_model_known_key_count(NULL));
    TEST_ASSERT_EQUAL(0U, ref_model_max_key_length(NULL));
    TEST_ASSERT_EQUAL(0U, ref_model_max_value_length(NULL));
    ref_model_destroy(model);
}

/* A caller that needs only the key passes no presence output. */
static void test_key_at_accepts_a_missing_presence_output(void)
{
    static const uint8_t key[] = {0x61U};
    static const uint8_t value[] = {0x71U};
    uint8_t output[1] = {0U};
    size_t key_length = 0U;
    struct ref_model *model = NULL;
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 1U, 1U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_key_at(model, 0U, output, sizeof(output), &key_length, NULL));
    TEST_ASSERT_EQUAL_UINT32(1U, key_length);
    TEST_ASSERT_EQUAL_HEX8(0x61U, output[0]);
    ref_model_destroy(model);
}

static void test_store_adapter_maps_invalid_context_and_unavailable_keys(void)
{
    static const uint8_t key[] = {0x08U};
    size_t value_length = 0U;
    struct ref_model *model = NULL;
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 1U, 1U, &model));
    struct kv_store store = ref_model_as_store(model);
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND,
                      store.get(store.context, key, sizeof(key), NULL, 0U, &value_length));
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND, store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT, store.sync(NULL));
    TEST_ASSERT_EQUAL(KV_STATUS_OK, store.reopen(store.context));
    store = ref_model_as_store(NULL);
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT, store.sync(store.context));
    ref_model_destroy(model);
}

/* The model holds empty values, but its kvapi view follows the kvapi contract: an empty value is
 * INVALID_ARGUMENT and leaves the key absent. */
static void test_store_view_refuses_an_empty_value(void)
{
    static const uint8_t key[] = {0x09U};
    size_t value_length = 0U;
    struct ref_model *model = NULL;
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 1U, 1U, &model));
    const struct kv_store store = ref_model_as_store(model);
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT,
                      store.put(store.context, key, sizeof(key), NULL, 0U));
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND,
                      store.get(store.context, key, sizeof(key), NULL, 0U, &value_length));
    ref_model_destroy(model);
}

static void test_put_copies_and_replaces_value(void)
{
    uint8_t key[] = {0x31U, 0x32U};
    static const uint8_t lookup_key[] = {0x31U, 0x32U};
    uint8_t first[] = {0xA1U, 0xA2U, 0xA3U};
    static const uint8_t second[] = {0xB1U, 0xB2U};
    uint8_t result[4] = {0U};
    size_t result_length = 0U;
    struct ref_model *model = NULL;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(2U, 4U, 4U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, key, sizeof(key), first, sizeof(first)));
    key[0] = 0x99U;
    first[0] = 0x99U;
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(model, lookup_key, sizeof(lookup_key), second, sizeof(second)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_get(model, lookup_key, sizeof(lookup_key), result,
                                                   sizeof(result), &result_length));
    TEST_ASSERT_EQUAL_UINT32(2U, result_length);
    TEST_ASSERT_EQUAL_HEX8(0xB1U, result[0]);
    TEST_ASSERT_EQUAL_HEX8(0xB2U, result[1]);
    ref_model_destroy(model);
}

static void test_deleted_key_does_not_release_unique_key_capacity(void)
{
    static const uint8_t first_key[] = {0x01U};
    static const uint8_t second_key[] = {0x02U};
    static const uint8_t value[] = {0x03U};
    struct ref_model *model = NULL;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 1U, 1U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(model, first_key, sizeof(first_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_delete(model, first_key, sizeof(first_key)));
    TEST_ASSERT_EQUAL(REF_STATUS_CAPACITY,
                      ref_model_put(model, second_key, sizeof(second_key), value, sizeof(value)));
    ref_model_destroy(model);
}

static void test_zero_length_value_is_distinct_from_missing_key(void)
{
    static const uint8_t key[] = {0x55U};
    size_t value_length = 9U;
    struct ref_model *model = NULL;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 1U, 1U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, key, sizeof(key), NULL, 0U));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_get(model, key, sizeof(key), NULL, 0U, &value_length));
    TEST_ASSERT_EQUAL_UINT32(0U, value_length);
    ref_model_destroy(model);
}

static void test_clone_copies_present_and_tracked_absent_keys(void)
{
    static const uint8_t key[] = {0x31U};
    static const uint8_t absent_key[] = {0x32U};
    static const uint8_t first[] = {0xA1U, 0xA2U};
    static const uint8_t second[] = {0xB1U, 0xB2U};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;
    bool present = true;
    struct ref_model *model = NULL;
    struct ref_model *clone = NULL;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(3U, 2U, 2U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, key, sizeof(key), first, sizeof(first)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(model, absent_key, sizeof(absent_key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_clone(model, &clone));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(model, key, sizeof(key), second, sizeof(second)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_get(clone, key, sizeof(key), output, sizeof(output),
                                                   &output_length));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(first, output, sizeof(first));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_key_at(clone, 1U, output, sizeof(output),
                                                      &output_length, &present));
    TEST_ASSERT_FALSE(present);
    TEST_ASSERT_EQUAL_UINT32(2U, ref_model_known_key_count(clone));
    ref_model_destroy(clone);
    ref_model_destroy(model);
}

static void test_delete_keeps_key_in_the_tracked_universe(void)
{
    static const uint8_t key[] = {0x4AU};
    static const uint8_t value[] = {0x71U};
    uint8_t key_out[2] = {0U};
    size_t key_length = 0U;
    bool present = true;
    struct ref_model *model = NULL;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 2U, 2U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_delete(model, key, sizeof(key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_key_at(model, 0U, key_out, sizeof(key_out), &key_length, &present));
    TEST_ASSERT_EQUAL_UINT32(1U, key_length);
    TEST_ASSERT_EQUAL_HEX8(key[0], key_out[0]);
    TEST_ASSERT_FALSE(present);
    ref_model_destroy(model);
}

static void test_get_buffer_too_small_preserves_output(void)
{
    static const uint8_t key[] = {0x11U};
    static const uint8_t value[] = {0x21U, 0x22U, 0x23U};
    uint8_t output[2] = {0xA5U, 0xA6U};
    size_t output_length = 77U;
    struct ref_model *model = NULL;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 1U, 4U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_BUFFER_TOO_SMALL, ref_model_get(model, key, sizeof(key), output,
                                                                 sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(77U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0xA5U, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xA6U, output[1]);
    ref_model_destroy(model);
}

static void test_put_rejects_capacity_without_mutating_model(void)
{
    static const uint8_t first_key[] = {0x01U};
    static const uint8_t second_key[] = {0x02U};
    static const uint8_t value[] = {0x03U};
    struct ref_model *model = NULL;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 1U, 1U, &model));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(model, first_key, sizeof(first_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_CAPACITY,
                      ref_model_put(model, second_key, sizeof(second_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_UINT32(1U, ref_model_known_key_count(model));
    ref_model_destroy(model);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_create_rejects_zero_capacity);
    RUN_TEST(test_create_rejects_invalid_dimensions_and_clears_output);
    RUN_TEST(test_create_rejects_size_overflow_before_allocation);
    RUN_TEST(test_mutators_reject_invalid_key_and_value_arguments);
    RUN_TEST(test_key_iteration_reports_range_and_buffer_errors);
    RUN_TEST(test_key_at_accepts_a_missing_presence_output);
    RUN_TEST(test_store_adapter_maps_invalid_context_and_unavailable_keys);
    RUN_TEST(test_store_view_refuses_an_empty_value);
    RUN_TEST(test_put_copies_and_replaces_value);
    RUN_TEST(test_deleted_key_does_not_release_unique_key_capacity);
    RUN_TEST(test_zero_length_value_is_distinct_from_missing_key);
    RUN_TEST(test_clone_copies_present_and_tracked_absent_keys);
    RUN_TEST(test_delete_keeps_key_in_the_tracked_universe);
    RUN_TEST(test_get_buffer_too_small_preserves_output);
    RUN_TEST(test_put_rejects_capacity_without_mutating_model);
    return UNITY_END();
}
