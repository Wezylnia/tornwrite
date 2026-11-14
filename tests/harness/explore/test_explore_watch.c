/* No test of this file reaches the statuses that the walk returns from its own host allocations
 * (NO_MEMORY) or from a choice driver or a scan run that fails (DEVICE_ERROR): the simulator does
 * not fail them, as test_explore_case.c notes. The watch callbacks return NO_MEMORY and
 * DEVICE_ERROR in the tests that check the walk stops with the status it received. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <explore/explore.h>
#include <flashdb_kv/scan_target.h>
#include <flashsim/trace.h>
#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* The LittleFS and FlashDB cases of this file: 16 sectors of 4096 bytes, read and program units of
 * 1 byte, and the workload seed 0x20261018, as in test_explore_case.c. */
static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_config flashdb_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

/* Capacities of the recorder. Its counts go on past them. */
#define RUN_CAPACITY       256U
#define CHOICE_CAPACITY    16U
#define OPERATION_CAPACITY 512U

void setUp(void)
{
}

void tearDown(void)
{
}

/* One begin or end call of the watch: the run's number, the number of flash operations that the
 * watch had seen when the call came, and, for an end call, the choices that the run took. */
struct run_call {
    uint64_t run_number;
    uint64_t operations_seen;
    size_t choice_count;
    uint32_t choices[CHOICE_CAPACITY];
};

/* One flash operation as the watch received it, and the run that was open when it arrived. */
struct run_operation {
    uint64_t run_number;
    uint64_t operation_index;
    enum fsim_trace_operation operation;
    uint64_t address_bytes;
    uint64_t length_bytes;
    uint32_t instance;
};

/* Capacity of the run outcomes that the recorder keeps. Its counts go on past it. */
#define OUTCOME_CAPACITY 512U

/* One run outcome call of the watch: the run's number, whether it was pruned, and the rule it
 * violated, or NULL. */
struct run_outcome_call {
    uint64_t run_number;
    bool pruned;
    const char *violation_rule;
};

/* What the watch saw. A begin or end call returns `begin_failure` or `end_failure` at the run
 * numbered `begin_fails_at_run` or `end_fails_at_run`, and OK at every other run. Run numbers start
 * at one, so a zero failure run never matches. */
struct watch_recorder {
    uint64_t open_run;
    size_t begin_count;
    size_t end_count;
    size_t operation_count;
    struct run_call begins[RUN_CAPACITY];
    struct run_call ends[RUN_CAPACITY];
    struct run_operation operations[OPERATION_CAPACITY];
    uint64_t begin_fails_at_run;
    enum scan_status begin_failure;
    uint64_t end_fails_at_run;
    enum scan_status end_failure;
    size_t outcome_count;
    struct run_outcome_call outcomes[OUTCOME_CAPACITY];
};

/* Stores a begin call and opens its run. The call's status is the failure at its run, or OK. */
static enum scan_status recorder_begin_run(void *context, uint64_t run_number)
{
    struct watch_recorder *recorder = context;
    if (recorder->begin_count < RUN_CAPACITY) {
        recorder->begins[recorder->begin_count].run_number = run_number;
        recorder->begins[recorder->begin_count].operations_seen = recorder->operation_count;
    }
    ++recorder->begin_count;
    recorder->open_run = run_number;
    return run_number == recorder->begin_fails_at_run ? recorder->begin_failure : SCAN_STATUS_OK;
}

/* Stores an end call with its choices and closes the open run. The call's status is the failure at
 * its run, or OK. */
static enum scan_status recorder_end_run(void *context, uint64_t run_number,
                                         const uint32_t *choices, size_t choice_count)
{
    struct watch_recorder *recorder = context;
    if (recorder->end_count < RUN_CAPACITY) {
        struct run_call *call = &recorder->ends[recorder->end_count];
        call->run_number = run_number;
        call->operations_seen = recorder->operation_count;
        call->choice_count = choice_count;
        for (size_t index = 0U; index < choice_count && index < CHOICE_CAPACITY; ++index) {
            call->choices[index] = choices[index];
        }
    }
    ++recorder->end_count;
    recorder->open_run = 0U;
    return run_number == recorder->end_fails_at_run ? recorder->end_failure : SCAN_STATUS_OK;
}

/* Stores a flash operation with the run that is open. */
static void recorder_operation(void *context, const struct fsim_device *device,
                               uint64_t operation_index, enum fsim_trace_operation operation,
                               uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    struct watch_recorder *recorder = context;
    (void)device;
    if (recorder->operation_count < OPERATION_CAPACITY) {
        struct run_operation *record = &recorder->operations[recorder->operation_count];
        record->run_number = recorder->open_run;
        record->operation_index = operation_index;
        record->operation = operation;
        record->address_bytes = address_bytes;
        record->length_bytes = length_bytes;
        record->instance = instance;
    }
    ++recorder->operation_count;
}

/* Stores the outcome of a run. */
static void recorder_outcome(void *context, uint64_t run_number, bool pruned,
                             const char *violation_rule)
{
    struct watch_recorder *recorder = context;
    if (recorder->outcome_count < OUTCOME_CAPACITY) {
        struct run_outcome_call *call = &recorder->outcomes[recorder->outcome_count];
        call->run_number = run_number;
        call->pruned = pruned;
        call->violation_rule = violation_rule;
    }
    ++recorder->outcome_count;
}

/* Returns a watch that reports to `recorder`. */
static struct explore_run_watch recorder_watch(struct watch_recorder *recorder)
{
    const struct explore_run_watch watch = {.begin_run = recorder_begin_run,
                                            .operation = recorder_operation,
                                            .end_run = recorder_end_run,
                                            .run_outcome = recorder_outcome,
                                            .context = recorder};
    return watch;
}

/* Returns the preload plan of `config` as scan_plan_preload finds it. The configurations of this
 * file have no preload, so the plan is reached. */
static struct scan_preload_plan find_plan_or_fail(const struct scan_target *target,
                                                  const struct scan_config *config)
{
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, config, &plan));
    return plan;
}

/* Explores the case at `cut_operation_index` with `watch`, which is NULL for none, and fails the
 * test when the exploration fails. The caller releases the result. */
static struct explore_case_result explore_watched_or_fail(const struct scan_target *target,
                                                          const struct scan_config *config,
                                                          uint64_t cut_operation_index,
                                                          const struct explore_limits *limits,
                                                          const struct explore_run_watch *watch)
{
    const struct scan_preload_plan plan = find_plan_or_fail(target, config);
    struct explore_case_result result = {0};
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        explore_case_watched(target, config, &plan, cut_operation_index, limits, watch, &result));
    return result;
}

/* Explores the case at `cut_operation_index` with explore_case and fails the test when the
 * exploration fails. The caller releases the result. */
static struct explore_case_result explore_unwatched_or_fail(const struct scan_target *target,
                                                            const struct scan_config *config,
                                                            uint64_t cut_operation_index,
                                                            const struct explore_limits *limits)
{
    struct explore_case_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_case(target, config, cut_operation_index, limits, &result));
    return result;
}

/* Checks that `result` is cleared: its counts are zero, it is not complete, and it holds no rule,
 * details or choices. */
static void assert_result_cleared(const struct explore_case_result *result)
{
    TEST_ASSERT_EQUAL_UINT64(0U, result->run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->first_violation_run);
    TEST_ASSERT_FALSE(result->complete);
    TEST_ASSERT_NULL(result->violation_rule);
    TEST_ASSERT_NULL(result->details);
    TEST_ASSERT_NULL(result->violation_choices);
    TEST_ASSERT_EQUAL_UINT(0U, result->violation_choice_count);
}

/* Checks that `result` is the complete walk of the LittleFS case at cut 33 with no value change: 4
 * runs in 4 states, none pruned, and no violation. */
static void assert_littlefs_cut_33_walk(const struct explore_case_result *result)
{
    TEST_ASSERT_TRUE(result->complete);
    TEST_ASSERT_EQUAL_UINT64(4U, result->run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(4U, result->state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->first_violation_run);
    TEST_ASSERT_NULL(result->violation_rule);
    TEST_ASSERT_NULL(result->details);
    TEST_ASSERT_NULL(result->violation_choices);
    TEST_ASSERT_EQUAL_UINT(0U, result->violation_choice_count);
}

/* Checks the reported fields of one flash operation of a run. */
static void assert_operation(const struct run_operation *operation, enum fsim_trace_operation kind,
                             uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    TEST_ASSERT_EQUAL_INT(kind, operation->operation);
    TEST_ASSERT_EQUAL_UINT64(address_bytes, operation->address_bytes);
    TEST_ASSERT_EQUAL_UINT64(length_bytes, operation->length_bytes);
    TEST_ASSERT_EQUAL_UINT32(instance, operation->instance);
}

/* The instance that makes the operation numbered `operation_number` in a run of the LittleFS case
 * at cut 33. Instance 1 formats the flash, runs the update and makes the cut at operation 33.
 * Instance 2 makes operations 34 to 40: its recovery mount and first state check, which ends at the
 * checkpoint call after operation 40. Instance 3 makes operations 41 to 73: the second cold mount
 * and the write probe. */
static uint32_t expected_littlefs_instance(size_t operation_number)
{
    if (operation_number <= 33U) {
        return 1U;
    }
    if (operation_number <= 40U) {
        return 2U;
    }
    return 3U;
}

/* The LittleFS case at cut 33 with no value change makes 4 runs, with the choices {0}, {1}, {2, 0}
 * and {2, 1} in that order. Each run makes 73 flash operations, which the watch reports between its
 * begin and its end: the begin of run n sees 73 (n - 1) operations, and its end sees 73 n. */
static void test_watch_brackets_each_littlefs_run_with_its_begin_and_end(void)
{
    static const size_t expected_choice_counts[4] = {1U, 1U, 2U, 2U};
    static const uint32_t expected_choices[4][2] = {{0U, 0U}, {1U, 0U}, {2U, 0U}, {2U, 1U}};
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result =
        explore_watched_or_fail(littlefs_scan_target(), &littlefs_config, 33U, &limits, &watch);

    TEST_ASSERT_EQUAL_UINT64(4U, recorder.begin_count);
    TEST_ASSERT_EQUAL_UINT64(4U, recorder.end_count);
    /* Four runs of 73 operations each. */
    TEST_ASSERT_EQUAL_UINT64(292U, recorder.operation_count);
    for (size_t run = 0U; run < 4U; ++run) {
        TEST_ASSERT_EQUAL_UINT64(run + 1U, recorder.begins[run].run_number);
        TEST_ASSERT_EQUAL_UINT64(73U * run, recorder.begins[run].operations_seen);
        TEST_ASSERT_EQUAL_UINT64(run + 1U, recorder.ends[run].run_number);
        TEST_ASSERT_EQUAL_UINT64(73U * (run + 1U), recorder.ends[run].operations_seen);
        TEST_ASSERT_EQUAL_UINT(expected_choice_counts[run], recorder.ends[run].choice_count);
        for (size_t choice = 0U; choice < expected_choice_counts[run]; ++choice) {
            TEST_ASSERT_EQUAL_UINT32(expected_choices[run][choice],
                                     recorder.ends[run].choices[choice]);
        }
    }
    for (size_t position = 0U; position < 292U; ++position) {
        TEST_ASSERT_EQUAL_UINT64((position / 73U) + 1U, recorder.operations[position].run_number);
        TEST_ASSERT_EQUAL_UINT64((position % 73U) + 1U,
                                 recorder.operations[position].operation_index);
    }
    explore_case_result_destroy(&result);
}

/* The instance of every operation of each LittleFS run follows expected_littlefs_instance. In the
 * trace of each run, operation 33 is the cut program of instance 1, 41 bytes at address 4302.
 * Instance 2 starts with two reads of 4 bytes, at addresses 0 and 4096, the first bytes of blocks 0
 * and 1 of 4096 bytes each. Operation 40 is the last read of instance 2, and the checkpoint call
 * follows it. Instance 3 starts with the same two reads, at operations 41 and 42, and ends with
 * operation 73, a read of 215 bytes at address 4287. */
static void test_watch_reports_the_instance_boundaries_of_each_littlefs_run(void)
{
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result =
        explore_watched_or_fail(littlefs_scan_target(), &littlefs_config, 33U, &limits, &watch);

    for (size_t position = 0U; position < 292U; ++position) {
        TEST_ASSERT_EQUAL_UINT32(expected_littlefs_instance((position % 73U) + 1U),
                                 recorder.operations[position].instance);
    }
    for (size_t run = 0U; run < 4U; ++run) {
        const size_t first = 73U * run;
        assert_operation(&recorder.operations[first + 32U], FSIM_TRACE_OPERATION_PROGRAM, 4302U,
                         41U, 1U);
        assert_operation(&recorder.operations[first + 33U], FSIM_TRACE_OPERATION_READ, 0U, 4U, 2U);
        assert_operation(&recorder.operations[first + 34U], FSIM_TRACE_OPERATION_READ, 4096U, 4U,
                         2U);
        assert_operation(&recorder.operations[first + 39U], FSIM_TRACE_OPERATION_READ, 0U, 4U, 2U);
        assert_operation(&recorder.operations[first + 40U], FSIM_TRACE_OPERATION_READ, 0U, 4U, 3U);
        assert_operation(&recorder.operations[first + 41U], FSIM_TRACE_OPERATION_READ, 4096U, 4U,
                         3U);
        assert_operation(&recorder.operations[first + 72U], FSIM_TRACE_OPERATION_READ, 4287U, 215U,
                         3U);
    }
    explore_case_result_destroy(&result);
}

/* The watched case gives the same result as explore_case for the same case: 4 runs in 4 states,
 * none pruned, and complete. */
static void test_watched_littlefs_case_matches_the_unwatched_case(void)
{
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result unwatched =
        explore_unwatched_or_fail(littlefs_scan_target(), &littlefs_config, 33U, &limits);
    struct explore_case_result watched =
        explore_watched_or_fail(littlefs_scan_target(), &littlefs_config, 33U, &limits, &watch);

    assert_littlefs_cut_33_walk(&unwatched);
    assert_littlefs_cut_33_walk(&watched);
    explore_case_result_destroy(&unwatched);
    explore_case_result_destroy(&watched);
}

/* A NULL watch gives the same result as the watched LittleFS case: 4 runs in 4 states, none
 * pruned, and complete. */
static void test_null_watch_gives_the_same_result_as_the_watched_littlefs_case(void)
{
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result =
        explore_watched_or_fail(littlefs_scan_target(), &littlefs_config, 33U, &limits, NULL);

    assert_littlefs_cut_33_walk(&result);
    explore_case_result_destroy(&result);
}

/* FlashDB cut 163 with two value changes and pruning: the walk makes 164 runs, and 30 of them are
 * pruned. The watch sees a begin and an end for each of the 164 runs, numbered 1 to 164 in order,
 * pruned runs included. Run 32 is the first violation, and its end call receives its choices: the
 * unstable state of the cut byte, nine reads of 0, a tenth of 1 and an eleventh of 0, as
 * test_pruning_keeps_the_first_violation_of_flashdb_cut_163 in test_explore_case.c records. */
static void test_watch_sees_every_flashdb_run_including_the_pruned_ones(void)
{
    static const uint32_t expected_choices[12] = {2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U};
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {2U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result =
        explore_watched_or_fail(flashdb_scan_target(), &flashdb_config, 163U, &limits, &watch);

    TEST_ASSERT_EQUAL_UINT64(164U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(30U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(32U, result.first_violation_run);
    TEST_ASSERT_EQUAL_UINT64(164U, recorder.begin_count);
    TEST_ASSERT_EQUAL_UINT64(164U, recorder.end_count);
    for (size_t run = 0U; run < 164U; ++run) {
        TEST_ASSERT_EQUAL_UINT64(run + 1U, recorder.begins[run].run_number);
        TEST_ASSERT_EQUAL_UINT64(run + 1U, recorder.ends[run].run_number);
    }
    TEST_ASSERT_EQUAL_UINT(12U, recorder.ends[31].choice_count);
    for (size_t choice = 0U; choice < 12U; ++choice) {
        TEST_ASSERT_EQUAL_UINT32(expected_choices[choice], recorder.ends[31].choices[choice]);
    }
    explore_case_result_destroy(&result);
}

/* A begin call that returns NO_MEMORY at run 2 stops the LittleFS case there. Run 1 completes with
 * its 73 operations, run 2 never starts, and the case returns NO_MEMORY with a cleared result. */
static void test_begin_run_failure_stops_the_littlefs_case_at_its_run(void)
{
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    recorder.begin_fails_at_run = 2U;
    recorder.begin_failure = SCAN_STATUS_NO_MEMORY;
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    const struct scan_preload_plan plan =
        find_plan_or_fail(littlefs_scan_target(), &littlefs_config);
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_NO_MEMORY,
                          explore_case_watched(littlefs_scan_target(), &littlefs_config, &plan, 33U,
                                               &limits, &watch, &result));
    assert_result_cleared(&result);
    TEST_ASSERT_EQUAL_UINT64(2U, recorder.begin_count);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.begins[0].run_number);
    TEST_ASSERT_EQUAL_UINT64(2U, recorder.begins[1].run_number);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.end_count);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.ends[0].run_number);
    TEST_ASSERT_EQUAL_UINT64(73U, recorder.operation_count);
}

/* An end call that returns DEVICE_ERROR at run 3 stops the LittleFS case there. Runs 1 to 3 each
 * begin and end, with their 219 operations reported, and the case returns DEVICE_ERROR with a
 * cleared result. */
static void test_end_run_failure_stops_the_littlefs_case_at_its_run(void)
{
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    recorder.end_fails_at_run = 3U;
    recorder.end_failure = SCAN_STATUS_DEVICE_ERROR;
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    const struct scan_preload_plan plan =
        find_plan_or_fail(littlefs_scan_target(), &littlefs_config);
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR,
                          explore_case_watched(littlefs_scan_target(), &littlefs_config, &plan, 33U,
                                               &limits, &watch, &result));
    assert_result_cleared(&result);
    TEST_ASSERT_EQUAL_UINT64(3U, recorder.begin_count);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.begins[0].run_number);
    TEST_ASSERT_EQUAL_UINT64(2U, recorder.begins[1].run_number);
    TEST_ASSERT_EQUAL_UINT64(3U, recorder.begins[2].run_number);
    TEST_ASSERT_EQUAL_UINT64(3U, recorder.end_count);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.ends[0].run_number);
    TEST_ASSERT_EQUAL_UINT64(2U, recorder.ends[1].run_number);
    TEST_ASSERT_EQUAL_UINT64(3U, recorder.ends[2].run_number);
    TEST_ASSERT_EQUAL_UINT64(219U, recorder.operation_count);
}

/* Fills `result` with values that a refused call must clear. */
static void fill_stale_result(struct explore_case_result *result)
{
    *result = (struct explore_case_result){7U, 7U, 7U, 7U, 7U, true, "rule", "details", NULL, 7U};
}

/* Explores the LittleFS case at cut 33 with `watch`, on a result that holds values which a refusal
 * must clear, and returns the status. The caller checks the result and the watch. */
static enum scan_status explore_refused_case(const struct explore_run_watch *watch,
                                             struct explore_case_result *result)
{
    const struct scan_preload_plan plan =
        find_plan_or_fail(littlefs_scan_target(), &littlefs_config);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    fill_stale_result(result);
    return explore_case_watched(littlefs_scan_target(), &littlefs_config, &plan, 33U, &limits,
                                watch, result);
}

/* Each function of a watch, NULL in turn, refuses the LittleFS case with INVALID_ARGUMENT before
 * any run: the result is cleared, and the watch's other functions are not called. */
static void test_watch_with_any_null_function_is_refused_before_any_run(void)
{
    struct watch_recorder recorder;
    struct explore_run_watch watch;
    struct explore_case_result result = {0};

    memset(&recorder, 0, sizeof(recorder));
    watch = recorder_watch(&recorder);
    watch.begin_run = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_refused_case(&watch, &result));
    assert_result_cleared(&result);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.end_count);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.operation_count);

    memset(&recorder, 0, sizeof(recorder));
    watch = recorder_watch(&recorder);
    watch.operation = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_refused_case(&watch, &result));
    assert_result_cleared(&result);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.begin_count);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.end_count);

    memset(&recorder, 0, sizeof(recorder));
    watch = recorder_watch(&recorder);
    watch.end_run = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_refused_case(&watch, &result));
    assert_result_cleared(&result);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.begin_count);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.operation_count);
}

/* A run limit of one stops the LittleFS case after run 1. That run begins, reports its operations
 * and ends with the choice {0} of the unchanged cut byte, and the case is not complete. */
static void test_run_limit_of_one_reports_one_run_and_stops_incomplete(void)
{
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits one_run = {0U, 1U, true, false, 0U, 0U, false};
    struct explore_case_result result =
        explore_watched_or_fail(littlefs_scan_target(), &littlefs_config, 33U, &one_run, &watch);

    TEST_ASSERT_EQUAL_UINT64(1U, result.run_count);
    TEST_ASSERT_FALSE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.begin_count);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.begins[0].run_number);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.end_count);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.ends[0].run_number);
    TEST_ASSERT_EQUAL_UINT(1U, recorder.ends[0].choice_count);
    TEST_ASSERT_EQUAL_UINT32(0U, recorder.ends[0].choices[0]);
    TEST_ASSERT_EQUAL_UINT64(73U, recorder.operation_count);
    explore_case_result_destroy(&result);
}

/* The arguments that explore_case_watched refuses with INVALID_ARGUMENT are refused before any run:
 * a NULL result, target, configuration, plan or limits, a zero run limit and a plan that is not
 * reached. Each refusal clears the result and calls no function of the watch. */
static void test_watched_case_refuses_invalid_arguments_before_any_run(void)
{
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    const struct explore_limits no_runs = {0U, 0U, true, false, 0U, 0U, false};
    const struct scan_preload_plan plan =
        find_plan_or_fail(littlefs_scan_target(), &littlefs_config);
    const struct scan_preload_plan unreached = {false, 0U};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case_watched(littlefs_scan_target(), &littlefs_config, &plan, 33U,
                                               &limits, &watch, NULL));
    fill_stale_result(&result);
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        explore_case_watched(NULL, &littlefs_config, &plan, 33U, &limits, &watch, &result));
    assert_result_cleared(&result);
    fill_stale_result(&result);
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        explore_case_watched(littlefs_scan_target(), NULL, &plan, 33U, &limits, &watch, &result));
    assert_result_cleared(&result);
    fill_stale_result(&result);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case_watched(littlefs_scan_target(), &littlefs_config, NULL, 33U,
                                               &limits, &watch, &result));
    assert_result_cleared(&result);
    fill_stale_result(&result);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case_watched(littlefs_scan_target(), &littlefs_config, &plan, 33U,
                                               NULL, &watch, &result));
    assert_result_cleared(&result);
    fill_stale_result(&result);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case_watched(littlefs_scan_target(), &littlefs_config, &plan, 33U,
                                               &no_runs, &watch, &result));
    assert_result_cleared(&result);
    fill_stale_result(&result);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case_watched(littlefs_scan_target(), &littlefs_config, &unreached,
                                               33U, &limits, &watch, &result));
    assert_result_cleared(&result);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.begin_count);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.end_count);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.operation_count);
}

/* Cut 34 is not a program operation of the LittleFS update, whose programs are the operations 33,
 * 35 and 117: the scan refuses the first run before any flash operation of it. The watch sees the
 * begin of run 1, no operation and no end, and the case returns INVALID_ARGUMENT with a cleared
 * result. */
static void test_run_that_the_scan_refuses_gets_a_begin_and_no_end(void)
{
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    const struct scan_preload_plan plan =
        find_plan_or_fail(littlefs_scan_target(), &littlefs_config);
    struct explore_case_result result;

    fill_stale_result(&result);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case_watched(littlefs_scan_target(), &littlefs_config, &plan, 34U,
                                               &limits, &watch, &result));
    assert_result_cleared(&result);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.begin_count);
    TEST_ASSERT_EQUAL_UINT64(1U, recorder.begins[0].run_number);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.end_count);
    TEST_ASSERT_EQUAL_UINT64(0U, recorder.operation_count);
}

/* The LittleFS case of cut 33 with the choice of completed units, as the explore_units_result
 * records of the double-read repeat of 2026-11-08 name it. */
static const struct scan_config littlefs_units_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .choose_completed_units = true,
};

/* The LittleFS case of cut 33 with completed units and no value change has no violation. Its
 * exploration record holds 155 runs, 40 of them pruned, and 115 checkpoint states (state_count),
 * with 155 = 115 + 40. A run that reaches a checkpoint state no earlier run reached is kept; a run
 * that reaches a state an earlier run reached is pruned unless it continues that run's choices.
 * Each run is reported once, in order, with no rule, and the pruned calls are the 40 pruned runs,
 * so a watch that dropped them would fail the count. */
static void test_run_outcome_reports_every_littlefs_run_in_order_with_no_rule(void)
{
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result = explore_watched_or_fail(
        littlefs_scan_target(), &littlefs_units_config, 33U, &limits, &watch);
    size_t pruned = 0U;

    TEST_ASSERT_EQUAL_UINT64(155U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(40U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(155U, recorder.outcome_count);
    for (size_t index = 0U; index < recorder.outcome_count; ++index) {
        TEST_ASSERT_EQUAL_UINT64(index + 1U, recorder.outcomes[index].run_number);
        TEST_ASSERT_NULL(recorder.outcomes[index].violation_rule);
        pruned += recorder.outcomes[index].pruned;
    }
    TEST_ASSERT_EQUAL_UINT64(40U, pruned);
    explore_case_result_destroy(&result);
}

/* The LittleFS case of cut 33 with the bound of one value change: 316 runs, 56 of them pruned, and
 * 4 violating runs, the first of which is run 310 and breaks recovery_not_writable. The counts are
 * those of the case's explore_units_result record in the double-read repeat. A pruned run violates
 * no rule. */
static void test_run_outcome_reports_the_violating_runs_of_a_littlefs_case(void)
{
    struct watch_recorder recorder;
    memset(&recorder, 0, sizeof(recorder));
    const struct explore_run_watch watch = recorder_watch(&recorder);
    const struct explore_limits limits = {1U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result = explore_watched_or_fail(
        littlefs_scan_target(), &littlefs_units_config, 33U, &limits, &watch);
    size_t violating = 0U;
    size_t pruned = 0U;
    size_t violating_and_pruned = 0U;

    TEST_ASSERT_EQUAL_UINT64(316U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(316U, recorder.outcome_count);
    TEST_ASSERT_EQUAL_UINT64(4U, result.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(310U, result.first_violation_run);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", result.violation_rule);
    for (size_t index = 0U; index < 309U; ++index) {
        TEST_ASSERT_EQUAL_UINT64(index + 1U, recorder.outcomes[index].run_number);
        TEST_ASSERT_NULL(recorder.outcomes[index].violation_rule);
    }
    TEST_ASSERT_EQUAL_UINT64(310U, recorder.outcomes[309U].run_number);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", recorder.outcomes[309U].violation_rule);
    for (size_t index = 0U; index < recorder.outcome_count; ++index) {
        const struct run_outcome_call *call = &recorder.outcomes[index];
        violating += call->violation_rule != NULL;
        pruned += call->pruned;
        violating_and_pruned += (call->violation_rule != NULL) & call->pruned;
    }
    TEST_ASSERT_EQUAL_UINT64(4U, violating);
    TEST_ASSERT_EQUAL_UINT64(56U, pruned);
    TEST_ASSERT_EQUAL_UINT64(0U, violating_and_pruned);
    explore_case_result_destroy(&result);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_run_outcome_reports_every_littlefs_run_in_order_with_no_rule);
    RUN_TEST(test_run_outcome_reports_the_violating_runs_of_a_littlefs_case);
    RUN_TEST(test_watch_brackets_each_littlefs_run_with_its_begin_and_end);
    RUN_TEST(test_watch_reports_the_instance_boundaries_of_each_littlefs_run);
    RUN_TEST(test_watched_littlefs_case_matches_the_unwatched_case);
    RUN_TEST(test_null_watch_gives_the_same_result_as_the_watched_littlefs_case);
    RUN_TEST(test_watch_sees_every_flashdb_run_including_the_pruned_ones);
    RUN_TEST(test_begin_run_failure_stops_the_littlefs_case_at_its_run);
    RUN_TEST(test_end_run_failure_stops_the_littlefs_case_at_its_run);
    RUN_TEST(test_watch_with_any_null_function_is_refused_before_any_run);
    RUN_TEST(test_run_limit_of_one_reports_one_run_and_stops_incomplete);
    RUN_TEST(test_watched_case_refuses_invalid_arguments_before_any_run);
    RUN_TEST(test_run_that_the_scan_refuses_gets_a_begin_and_no_end);
    return UNITY_END();
}
