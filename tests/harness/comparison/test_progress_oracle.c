/* The oracle check of the final recovery of the progress measure, on the LittleFS adapter in its
 * in-place put mode and in its staged mode, with the standard comparison workload of seed
 * 0x20261018 (24 keys and 2000 operations). Each test measures the run of its library first.
 * Statuses of comparison_check_final_state reached below: INVALID_ARGUMENT and DEVICE_ERROR. A
 * failed store read during the check is not a status of the call: its outcome records it, and a
 * test below asserts that record. NO_MEMORY needs a failed host allocation, which no input of this
 * harness causes, so it has no test here. The mount and read failures wrap the in-place target: its
 * mount fails on the call that the test names, and its reads fail from that call on. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <comparison/comparison.h>
#include <kvapi/kvapi.h>
#include <littlefs_kv/scan_target.h>
#include <oracle/oracle.h>
#include <scan/scan.h>
#include <workload/workload.h>

#include "progress_oracle.h"
#include "session.h"
#include "unity.h"

/* The seed of the standard workload that the cut position below is measured on. */
#define TEST_SEED UINT64_C(0x20261018)
/* The cut position at which the in-place put leaves a partial value, and the standard workload's
 * key and operation counts. */
#define TEST_CUT_POSITION    10U
#define TEST_KEY_COUNT       24U
#define TEST_OPERATION_COUNT 2000U
/* The interruption counts at which the in-place put is cut at position 10 and fails the check. */
#define TEST_VIOLATING_COUNT_COUNT 4U
/* The index of the first step of the run, which is a get, and the step after it. */
#define TEST_FIRST_STEP  0U
#define TEST_SECOND_STEP 1U

typedef enum kv_status (*hook_get_function)(void *context, const uint8_t *key,
                                            size_t key_length_bytes, uint8_t *value,
                                            size_t value_capacity_bytes, size_t *value_length_out);

static struct comparison_config config;
static struct comparison_library library;
static struct comparison_run run;
static struct comparison_recovery_progress progress;
static struct wl_operation operations[TEST_OPERATION_COUNT];

static const struct scan_target *hook_inner = NULL;
static struct scan_target hooked_target;
static hook_get_function hook_inner_get = NULL;
static uint32_t hook_mount_calls = 0U;
static uint32_t hook_fail_mount_call = 0U;
static uint32_t hook_fail_reads_from_call = 0U;

/* Fails the mount call numbered `hook_fail_mount_call`, when that is nonzero, and counts the calls.
 */
static enum scan_status hooked_mount(void *adapter)
{
    hook_mount_calls++;
    if (hook_mount_calls == hook_fail_mount_call) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return hook_inner->mount(adapter);
}

/* Fails every read once the mount call numbered `hook_fail_reads_from_call` has happened. */
static enum kv_status hooked_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                 uint8_t *value, size_t value_capacity_bytes,
                                 size_t *value_length_out)
{
    if (hook_fail_reads_from_call != 0U && hook_mount_calls >= hook_fail_reads_from_call) {
        return KV_STATUS_IO_ERROR;
    }
    return hook_inner_get(context, key, key_length_bytes, value, value_capacity_bytes,
                          value_length_out);
}

static struct kv_store hooked_as_store(void *adapter)
{
    struct kv_store store = hook_inner->as_store(adapter);

    hook_inner_get = store.get;
    store.get = hooked_get;
    return store;
}

void setUp(void)
{
    memset(&config, 0, sizeof(config));
    memset(&library, 0, sizeof(library));
    memset(&run, 0, sizeof(run));
    memset(&progress, 0, sizeof(progress));
    hook_inner = littlefs_in_place_scan_target();
    hooked_target = *hook_inner;
    hooked_target.mount = hooked_mount;
    hooked_target.as_store = hooked_as_store;
    hook_mount_calls = 0U;
    hook_fail_mount_call = 0U;
    hook_fail_reads_from_call = 0U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_standard_config(&config, TEST_SEED));
    TEST_ASSERT_EQUAL(TEST_KEY_COUNT, config.key_count);
    TEST_ASSERT_EQUAL(TEST_OPERATION_COUNT, config.operation_count);
    library.target = &hooked_target;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate(TEST_SEED, config.key_count, operations, config.operation_count));
}

void tearDown(void)
{
    comparison_run_destroy(&run);
}

static void measure_position(uint32_t interruption_count)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_recovery_progress(
                          &config, &library, &run, TEST_CUT_POSITION, interruption_count,
                          COMPARISON_PROGRESS_BUDGET_DIVISOR, &progress));
}

/* Measures one interrupted recovery with no failure and returns how many mounts the measure made.
 * The last of them is the final recovery. */
static uint32_t count_mounts_of_one_interrupted_measure(void)
{
    hook_mount_calls = 0U;
    hook_fail_mount_call = 0U;
    hook_fail_reads_from_call = 0U;
    measure_position(1U);
    return hook_mount_calls;
}

/* The in-place put cut at position 10 leaves the cut key with a shorter or empty value, which holds
 * neither the state before the cut nor the state after it: the check reports the partial value.
 * Each count of interrupted recoveries stops at the same cut, so each record reports it. All 24
 * keys of the workload are read. */
void test_in_place_put_cut_at_position_ten_violates_the_atomicity_rule(void)
{
    static const uint32_t counts[TEST_VIOLATING_COUNT_COUNT] = {1U, 2U, 4U, 8U};

    for (size_t index = 0U; index < TEST_VIOLATING_COUNT_COUNT; ++index) {
        measure_position(counts[index]);
        TEST_ASSERT_TRUE(progress.oracle.checked);
        TEST_ASSERT_EQUAL(ORACLE_RULE_CUT_PARTIAL_VALUE, progress.oracle.rule);
        TEST_ASSERT_EQUAL(KV_STATUS_OK, progress.oracle.store_status);
        TEST_ASSERT_EQUAL_UINT32(TEST_KEY_COUNT, progress.oracle.keys_checked);
    }
}

/* The staged put writes a new file and renames it over the key's file, so a cut at the same
 * position leaves either the old value or the new one, and the check reports no rule. */
void test_staged_put_cut_at_the_same_position_passes_the_atomicity_check(void)
{
    static const uint32_t counts[] = {1U, 8U};

    comparison_run_destroy(&run);
    library.target = littlefs_scan_target();
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
    for (size_t index = 0U; index < sizeof(counts) / sizeof(counts[0]); ++index) {
        measure_position(counts[index]);
        TEST_ASSERT_TRUE(progress.oracle.checked);
        TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, progress.oracle.rule);
        TEST_ASSERT_EQUAL(KV_STATUS_OK, progress.oracle.store_status);
        TEST_ASSERT_EQUAL_UINT32(TEST_KEY_COUNT, progress.oracle.keys_checked);
    }
}

/* The final recovery is the last mount of the measure, and nothing mounts after it. A mount that
 * fails there gives the final recovery's mount status, and the check does not run. */
void test_failed_final_mount_leaves_the_check_unchecked(void)
{
    const uint32_t final_mount_call = count_mounts_of_one_interrupted_measure();

    hook_mount_calls = 0U;
    hook_fail_mount_call = final_mount_call;
    measure_position(1U);
    TEST_ASSERT_EQUAL_UINT32(final_mount_call, hook_mount_calls);
    TEST_ASSERT_EQUAL(SCAN_STATUS_DEVICE_ERROR, progress.mount_status);
    TEST_ASSERT_EQUAL_UINT32(1U, progress.interrupted_count);
    TEST_ASSERT_FALSE(progress.probed);
    TEST_ASSERT_FALSE(progress.oracle.checked);
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, progress.oracle.rule);
    TEST_ASSERT_EQUAL_UINT32(0U, progress.oracle.keys_checked);
}

/* The check reads every key through the store after the final mount, and a read that fails there
 * is an outcome of the check. The check runs to its end and records the failure, with the status of
 * the read that it judged first, and the measure goes on: the final recovery's mount and probe are
 * unchanged. Every key is read, so all of them count as read. */
void test_failed_read_after_the_final_mount_is_recorded_as_an_execution_failure(void)
{
    const uint32_t final_mount_call = count_mounts_of_one_interrupted_measure();

    hook_mount_calls = 0U;
    hook_fail_reads_from_call = final_mount_call;
    measure_position(1U);
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK, progress.mount_status);
    TEST_ASSERT_TRUE(progress.probed);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, progress.probe_status);
    TEST_ASSERT_TRUE(progress.oracle.checked);
    TEST_ASSERT_TRUE(progress.oracle.execution_failed);
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, progress.oracle.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_IO_ERROR, progress.oracle.store_status);
    TEST_ASSERT_EQUAL_UINT32(TEST_KEY_COUNT, progress.oracle.keys_checked);
}

/* Each null argument, a cut step past the end of the run, and an operation index outside the
 * workload each give INVALID_ARGUMENT, and the outcome keeps its initial value. */
void test_final_state_check_rejects_null_and_out_of_range_arguments_with_invalid_argument(void)
{
    struct comparison_session session;
    struct comparison_progress_oracle oracle = {0};

    memset(&session, 0, sizeof(session));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_check_final_state(NULL, &config, &run, operations, TEST_SECOND_STEP, &oracle));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_check_final_state(&session, &config, &run, NULL, TEST_SECOND_STEP, &oracle));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_check_final_state(&session, &config, &run, operations, TEST_SECOND_STEP, NULL));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_check_final_state(&session, &config, &run, operations, run.step_count, &oracle));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_check_final_state(&session, NULL, &run, operations, TEST_SECOND_STEP, &oracle));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_check_final_state(&session, &config, NULL, operations,
                                                   TEST_SECOND_STEP, &oracle));
    struct comparison_step *steps = run.steps;
    run.steps = NULL;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_check_final_state(&session, &config, &run, operations,
                                                   TEST_SECOND_STEP, &oracle));
    run.steps = steps;
    run.steps[TEST_SECOND_STEP].operation_index = config.operation_count;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_check_final_state(&session, &config, &run, operations,
                                                   TEST_SECOND_STEP, &oracle));
    TEST_ASSERT_FALSE(oracle.checked);
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, oracle.rule);
}

/* A put that the run accepted, on a key outside the workload, cannot be applied to the reference:
 * the model holds exactly the workload's keys and no more, so its put reports no space. The check
 * maps that refusal to DEVICE_ERROR before it reads the store. */
void test_put_to_an_untracked_key_fails_the_check_with_device_error(void)
{
    struct comparison_session session;
    struct comparison_progress_oracle oracle = {0};
    const struct wl_operation untracked_put = {WL_OPERATION_PUT, TEST_KEY_COUNT, 1U};

    memset(&session, 0, sizeof(session));
    operations[run.steps[TEST_FIRST_STEP].operation_index] = untracked_put;
    run.steps[TEST_FIRST_STEP].kind = COMPARISON_STEP_PUT;
    run.steps[TEST_FIRST_STEP].status = KV_STATUS_OK;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_DEVICE_ERROR,
                      comparison_check_final_state(&session, &config, &run, operations,
                                                   TEST_SECOND_STEP, &oracle));
    TEST_ASSERT_FALSE(oracle.checked);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_in_place_put_cut_at_position_ten_violates_the_atomicity_rule);
    RUN_TEST(test_staged_put_cut_at_the_same_position_passes_the_atomicity_check);
    RUN_TEST(test_failed_final_mount_leaves_the_check_unchecked);
    RUN_TEST(test_failed_read_after_the_final_mount_is_recorded_as_an_execution_failure);
    RUN_TEST(test_final_state_check_rejects_null_and_out_of_range_arguments_with_invalid_argument);
    RUN_TEST(test_put_to_an_untracked_key_fails_the_check_with_device_error);
    return UNITY_END();
}
