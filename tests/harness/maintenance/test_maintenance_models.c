/* The committed state after the first steps of a measured workload, and the live key count of a
 * model, on a table of steps that covers each way a step changes the state: a put or a delete that
 * the library accepted or refused, a transaction that commits, one that aborts, and one whose
 * commit the library refuses.
 *
 * Statuses that no test returns: NO_MEMORY, an allocation failure in a host module, and the
 * statuses of a step that the model refuses, which a measured run never records. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <unity.h>

#include "sample_internal.h"

#define KEY_COUNT  4U
#define STEP_COUNT 18U

void setUp(void)
{
}
void tearDown(void)
{
}

/* The steps, one per line with its number: the kind, the key, the generation, whether the library
 * accepted it and whether it ran inside a transaction. */
static struct maintenance_step steps[STEP_COUNT] = {
    {WL_OPERATION_PUT, 0U, 1U, true, false},                 /* 1: put key 0 */
    {WL_OPERATION_PUT, 1U, 2U, false, false},                /* 2: put key 1, refused */
    {WL_OPERATION_TRANSACTION_BEGIN, 0U, 0U, false, false},  /* 3 */
    {WL_OPERATION_PUT, 1U, 3U, true, true},                  /* 4: put key 1 */
    {WL_OPERATION_DELETE, 0U, 4U, true, true},               /* 5: delete key 0 */
    {WL_OPERATION_PUT, 2U, 5U, false, true},                 /* 6: put key 2, refused */
    {WL_OPERATION_TRANSACTION_COMMIT, 0U, 0U, true, false},  /* 7 */
    {WL_OPERATION_TRANSACTION_BEGIN, 0U, 0U, false, false},  /* 8 */
    {WL_OPERATION_PUT, 3U, 6U, true, true},                  /* 9: put key 3 */
    {WL_OPERATION_TRANSACTION_ABORT, 0U, 0U, false, false},  /* 10 */
    {WL_OPERATION_DELETE, 1U, 7U, true, false},              /* 11: delete key 1 */
    {WL_OPERATION_TRANSACTION_BEGIN, 0U, 0U, false, false},  /* 12 */
    {WL_OPERATION_PUT, 0U, 8U, true, true},                  /* 13: put key 0 */
    {WL_OPERATION_TRANSACTION_COMMIT, 0U, 0U, false, false}, /* 14, refused */
    {WL_OPERATION_PUT, 0U, 9U, true, false},                 /* 15: put key 0 */
    {WL_OPERATION_TRANSACTION_BEGIN, 0U, 0U, false, false},  /* 16 */
    {WL_OPERATION_PUT, 2U, 10U, true, true},                 /* 17: put key 2 */
    {WL_OPERATION_TRANSACTION_COMMIT, 0U, 0U, true, false},  /* 18 */
};

/* Builds the model after `end` steps and checks each key against `generations`, the generation of
 * the value that the key holds or 0 for a key that is absent, and the live key count. */
static void expect_state(size_t end, const uint32_t generations[KEY_COUNT], size_t live)
{
    const struct maintenance_measure measure = {.steps = steps};
    struct ref_model *model = NULL;
    char message[32];

    (void)snprintf(message, sizeof(message), "after %zu steps", end);
    TEST_ASSERT_EQUAL_MESSAGE(MAINTENANCE_STATUS_OK,
                              maintenance_models_after_steps(&measure, KEY_COUNT, end, &model),
                              message);
    TEST_ASSERT_NOT_NULL(model);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(KEY_COUNT, (unsigned)ref_model_known_key_count(model), message);
    for (uint32_t key_id = 0U; key_id < KEY_COUNT; ++key_id) {
        uint8_t key[WL_KEY_BYTES];
        uint8_t actual[WL_VALUE_BYTES];
        size_t length = 0U;

        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(key_id, key));
        const enum ref_status status =
            ref_model_get(model, key, sizeof(key), actual, sizeof(actual), &length);
        if (generations[key_id] == 0U) {
            TEST_ASSERT_EQUAL_MESSAGE(REF_STATUS_NOT_FOUND, status, message);
        } else {
            uint8_t expected[WL_VALUE_BYTES];

            TEST_ASSERT_EQUAL_MESSAGE(REF_STATUS_OK, status, message);
            TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(key_id, generations[key_id], expected));
            TEST_ASSERT_EQUAL_UINT_MESSAGE(sizeof(expected), (unsigned)length, message);
            TEST_ASSERT_EQUAL_MEMORY_MESSAGE(expected, actual, sizeof(expected), message);
        }
    }
    TEST_ASSERT_EQUAL_UINT_MESSAGE((unsigned)live, (unsigned)maintenance_model_live_count(model),
                                   message);
    ref_model_destroy(model);
}

/* No step has run: every key is tracked and none holds a value. */
static void test_no_step_leaves_every_key_absent(void)
{
    static const uint32_t none[KEY_COUNT] = {0U, 0U, 0U, 0U};

    expect_state(0U, none, 0U);
}

/* A put outside a transaction applies at once; a refused put changes nothing; a begin changes
 * nothing, and the puts and deletes of an open transaction wait for its commit. */
static void test_top_level_steps_apply_at_once_and_transaction_steps_wait(void)
{
    static const uint32_t after_one[KEY_COUNT] = {1U, 0U, 0U, 0U};

    expect_state(1U, after_one, 1U);
    expect_state(2U, after_one, 1U);
    expect_state(3U, after_one, 1U);
    expect_state(5U, after_one, 1U);
    expect_state(6U, after_one, 1U);
}

/* The commit applies the accepted puts and deletes of its transaction together and leaves out the
 * put that the library refused: key 1 takes generation 3 and key 0 is deleted. */
static void test_a_commit_applies_the_accepted_operations_of_its_transaction(void)
{
    static const uint32_t after_commit[KEY_COUNT] = {0U, 3U, 0U, 0U};

    expect_state(7U, after_commit, 1U);
    expect_state(8U, after_commit, 1U);
}

/* An abort drops the put of its transaction. */
static void test_an_abort_drops_the_operations_of_its_transaction(void)
{
    static const uint32_t after_commit[KEY_COUNT] = {0U, 3U, 0U, 0U};

    expect_state(9U, after_commit, 1U);
    expect_state(10U, after_commit, 1U);
}

/* A delete outside a transaction applies at once. */
static void test_a_top_level_delete_applies_at_once(void)
{
    static const uint32_t none[KEY_COUNT] = {0U, 0U, 0U, 0U};

    expect_state(11U, none, 0U);
}

/* A commit that the library refused drops the put of its transaction, and the put after it
 * applies. */
static void test_a_refused_commit_drops_its_operations(void)
{
    static const uint32_t none[KEY_COUNT] = {0U, 0U, 0U, 0U};
    static const uint32_t after_put[KEY_COUNT] = {9U, 0U, 0U, 0U};

    expect_state(12U, none, 0U);
    expect_state(14U, none, 0U);
    expect_state(15U, after_put, 1U);
}

/* The commit of the last transaction applies its own put and none of the earlier transactions'
 * puts, which are over. */
static void test_a_commit_applies_only_its_own_transaction(void)
{
    static const uint32_t after_last_commit[KEY_COUNT] = {9U, 0U, 10U, 0U};

    expect_state(17U, (const uint32_t[KEY_COUNT]){9U, 0U, 0U, 0U}, 1U);
    expect_state(18U, after_last_commit, 2U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_no_step_leaves_every_key_absent);
    RUN_TEST(test_top_level_steps_apply_at_once_and_transaction_steps_wait);
    RUN_TEST(test_a_commit_applies_the_accepted_operations_of_its_transaction);
    RUN_TEST(test_an_abort_drops_the_operations_of_its_transaction);
    RUN_TEST(test_a_top_level_delete_applies_at_once);
    RUN_TEST(test_a_refused_commit_drops_its_operations);
    RUN_TEST(test_a_commit_applies_only_its_own_transaction);
    return UNITY_END();
}
