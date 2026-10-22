/* Statuses that no test returns, with their reasons. REF_STATUS_NO_MEMORY is not reached: the
 * allocation failures of this host module are not simulated. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <refmodel/refmodel.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"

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

static void test_get_and_delete_report_a_missing_key_as_not_found(void)
{
    static const uint8_t key[] = {0x31U};
    static const uint8_t value[] = {0xA1U};
    uint8_t buffer[1] = {0x5AU};
    size_t value_length = 77U;
    struct ref_model *model = NULL;
    if (ref_model_create(2U, 1U, 1U, &model) != REF_STATUS_OK) {
        TEST_FAIL_MESSAGE("the reference model cannot be created");
    }
    TEST_ASSERT_EQUAL(REF_STATUS_NOT_FOUND, ref_model_get(model, key, sizeof(key), buffer,
                                                          sizeof(buffer), &value_length));
    TEST_ASSERT_EQUAL_UINT8(0x5AU, buffer[0]);
    TEST_ASSERT_EQUAL_UINT(77U, value_length);
    TEST_ASSERT_EQUAL(REF_STATUS_NOT_FOUND, ref_model_delete(model, key, sizeof(key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_delete(model, key, sizeof(key)));
    TEST_ASSERT_EQUAL(REF_STATUS_NOT_FOUND, ref_model_delete(model, key, sizeof(key)));
    TEST_ASSERT_EQUAL(REF_STATUS_NOT_FOUND, ref_model_get(model, key, sizeof(key), buffer,
                                                          sizeof(buffer), &value_length));
    ref_model_destroy(model);
}

static void test_key_length_accepts_the_maximum_and_refuses_one_byte_more(void)
{
    static const uint8_t maximal_key[] = {0x01U, 0x02U, 0x03U};
    static const uint8_t longer_key[] = {0x01U, 0x02U, 0x03U, 0x04U};
    static const uint8_t value[] = {0xB2U, 0xB3U};
    static const uint8_t longer_value[] = {0xB2U, 0xB3U, 0xB4U};
    struct ref_model *model = NULL;
    if (ref_model_create(1U, 3U, 2U, &model) != REF_STATUS_OK) {
        TEST_FAIL_MESSAGE("the reference model cannot be created");
    }
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(model, maximal_key, sizeof(maximal_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(REF_STATUS_INVALID_ARGUMENT,
                      ref_model_put(model, longer_key, sizeof(longer_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(
        REF_STATUS_INVALID_ARGUMENT,
        ref_model_put(model, maximal_key, sizeof(maximal_key), longer_value, sizeof(longer_value)));
    TEST_ASSERT_EQUAL_UINT32(1U, ref_model_known_key_count(model));
    ref_model_destroy(model);
}

/* The expected state of one key of the generated sequence, in the model of a linear map. */
struct ref_expected {
    bool present;
    bool tracked;
    uint8_t value[3];
    size_t value_length;
};

/* Counts the operations of a generated sequence, by the statuses they returned. */
struct ref_counts {
    size_t found_gets;
    size_t missing_gets;
    size_t deletes;
    size_t missing_deletes;
    size_t empty_puts;
};

#define REF_GENERATED_CASES 128U
#define REF_KEY_COUNT       4U
#define REF_MAX_KEY_BYTES   3U
#define REF_MAX_VALUE_BYTES 3U

static const uint8_t ref_keys[REF_KEY_COUNT][REF_MAX_KEY_BYTES] = {
    {0x01U, 0x00U, 0x00U}, {0x02U, 0x03U, 0x00U}, {0x04U, 0x05U, 0x06U}, {0x07U, 0x00U, 0x00U}};
static const size_t ref_key_lengths[REF_KEY_COUNT] = {1U, 2U, 3U, 1U};
static const uint64_t ref_seeds[] = {UINT64_C(0x20261018), UINT64_C(0),
                                     UINT64_C(0xFFFFFFFFFFFFFFFF)};

/* Stops the test, naming the seed and the case index of a generated check that failed. */
static void fail_ref_case(uint64_t seed, size_t index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   index);
    TEST_FAIL_MESSAGE(message);
}

static void expect_status(enum ref_status actual, enum ref_status expected, uint64_t seed,
                          size_t index)
{
    if (actual != expected) {
        fail_ref_case(seed, index);
    }
}

static void apply_put(struct ref_model *model, struct ref_expected *expected,
                      struct input_generator *generator, size_t key, uint64_t seed, size_t index,
                      struct ref_counts *counts)
{
    uint8_t value[REF_MAX_VALUE_BYTES] = {0U};
    const size_t value_length = (size_t)input_generator_below(generator, REF_MAX_VALUE_BYTES + 1U);
    for (size_t offset = 0U; offset < value_length; ++offset) {
        value[offset] = (uint8_t)input_generator_below(generator, 256U);
    }
    expect_status(ref_model_put(model, ref_keys[key], ref_key_lengths[key], value, value_length),
                  REF_STATUS_OK, seed, index);
    expected[key].present = true;
    expected[key].tracked = true;
    expected[key].value_length = value_length;
    for (size_t offset = 0U; offset < value_length; ++offset) {
        expected[key].value[offset] = value[offset];
    }
    if (value_length == 0U) {
        counts->empty_puts += 1U;
    }
}

static void apply_get(const struct ref_model *model, const struct ref_expected *expected,
                      size_t key, uint64_t seed, size_t index, struct ref_counts *counts)
{
    uint8_t buffer[REF_MAX_VALUE_BYTES] = {0U};
    size_t value_length = 0U;
    const enum ref_status status = ref_model_get(model, ref_keys[key], ref_key_lengths[key], buffer,
                                                 sizeof(buffer), &value_length);
    if (!expected[key].present) {
        expect_status(status, REF_STATUS_NOT_FOUND, seed, index);
        counts->missing_gets += 1U;
        return;
    }
    expect_status(status, REF_STATUS_OK, seed, index);
    if (value_length != expected[key].value_length) {
        fail_ref_case(seed, index);
    }
    for (size_t offset = 0U; offset < value_length; ++offset) {
        if (buffer[offset] != expected[key].value[offset]) {
            fail_ref_case(seed, index);
        }
    }
    counts->found_gets += 1U;
}

static void apply_delete(struct ref_model *model, struct ref_expected *expected, size_t key,
                         uint64_t seed, size_t index, struct ref_counts *counts)
{
    if (!expected[key].present) {
        expect_status(ref_model_delete(model, ref_keys[key], ref_key_lengths[key]),
                      REF_STATUS_NOT_FOUND, seed, index);
        counts->missing_deletes += 1U;
        return;
    }
    expect_status(ref_model_delete(model, ref_keys[key], ref_key_lengths[key]), REF_STATUS_OK, seed,
                  index);
    expected[key].present = false;
    counts->deletes += 1U;
}

static void apply_track(struct ref_model *model, struct ref_expected *expected, size_t key,
                        uint64_t seed, size_t index)
{
    expect_status(ref_model_track_key(model, ref_keys[key], ref_key_lengths[key]), REF_STATUS_OK,
                  seed, index);
    expected[key].tracked = true;
}

/* Applies one operation of a generated sequence to the model and to the linear map. */
static void apply_operation(struct ref_model *model, struct ref_expected *expected,
                            struct input_generator *generator, uint64_t seed, size_t index,
                            struct ref_counts *counts)
{
    const size_t key = (size_t)input_generator_below(generator, REF_KEY_COUNT);
    const uint64_t operation = input_generator_below(generator, 4U);
    if (operation == 0U) {
        apply_put(model, expected, generator, key, seed, index, counts);
    } else if (operation == 1U) {
        apply_get(model, expected, key, seed, index, counts);
    } else if (operation == 2U) {
        apply_delete(model, expected, key, seed, index, counts);
    } else {
        apply_track(model, expected, key, seed, index);
    }
}

/* Checks that the model counts the same tracked keys as the linear map. */
static void expect_known_key_count(const struct ref_model *model,
                                   const struct ref_expected *expected, uint64_t seed, size_t index)
{
    size_t tracked_count = 0U;
    for (size_t slot = 0U; slot < REF_KEY_COUNT; ++slot) {
        if (expected[slot].tracked) {
            tracked_count += 1U;
        }
    }
    if (ref_model_known_key_count(model) != tracked_count) {
        fail_ref_case(seed, index);
    }
}

/* Asserts that a generated sequence reached each kind of operation and each empty value. */
static void expect_every_operation_class(const struct ref_counts *counts)
{
    ASSERT_CLASS_REACHED(counts->found_gets);
    ASSERT_CLASS_REACHED(counts->missing_gets);
    ASSERT_CLASS_REACHED(counts->deletes);
    ASSERT_CLASS_REACHED(counts->missing_deletes);
    ASSERT_CLASS_REACHED(counts->empty_puts);
}

static void expect_ref_model_matches_linear_map_for_seed(uint64_t seed)
{
    struct input_generator generator = {seed};
    struct ref_model *model = NULL;
    struct ref_expected expected[REF_KEY_COUNT] = {{false, false, {0U, 0U, 0U}, 0U}};
    struct ref_counts counts = {0U, 0U, 0U, 0U, 0U};
    if (ref_model_create(REF_KEY_COUNT, REF_MAX_KEY_BYTES, REF_MAX_VALUE_BYTES, &model) !=
        REF_STATUS_OK) {
        TEST_FAIL_MESSAGE("the reference model cannot be created");
    }
    for (size_t index = 0U; index < REF_GENERATED_CASES; ++index) {
        apply_operation(model, expected, &generator, seed, index, &counts);
        expect_known_key_count(model, expected, seed, index);
    }
    ref_model_destroy(model);
    expect_every_operation_class(&counts);
}

static void test_generated_sequences_match_a_linear_map_for_three_seeds(void)
{
    for (size_t seed_index = 0U; seed_index < sizeof(ref_seeds) / sizeof(ref_seeds[0]);
         ++seed_index) {
        expect_ref_model_matches_linear_map_for_seed(ref_seeds[seed_index]);
    }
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
    RUN_TEST(test_get_and_delete_report_a_missing_key_as_not_found);
    RUN_TEST(test_key_length_accepts_the_maximum_and_refuses_one_byte_more);
    RUN_TEST(test_generated_sequences_match_a_linear_map_for_three_seeds);
    return UNITY_END();
}
