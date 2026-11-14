/* Resolution at first access against eager draws, on the boundary stores.
 *
 * For each program case of a store and each completed-unit count c, the test enumerates every
 * pattern of programmed and unchanged bits of the interrupted byte with the eager torn program. It
 * walks the same case with 0 value changes, a settling program and a mixed-byte bound of 1, and
 * takes the runs with that count. The outcome of a run is its rule and details, or "none" for a
 * clean run. For each count:
 * - the distinct outcomes of the walk, its unstable runs included, equal the distinct outcomes of
 *   the eager patterns;
 * - where the walk draws the state of the interrupted byte, its runs with programmed, unchanged
 *   and mixed states equal the eager patterns one for one.
 *
 * A walk run that the lookup never reads does not draw the state of the byte. The eager patterns
 * then give the same outcome, so the walk has one run per count. The cases of such a byte are
 * passed as `false` below. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <explore/explore.h>
#include <scan/deferred_case.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <unity.h>

#include "boundary_stores.h"

#define RUN_LIMIT           65536U
#define OUTCOME_BYTES       320U
#define SEED_COUNT          3U
#define WALK_STATE_INDEX    1U
#define WALK_STATE_UNSTABLE 2U
#define EAGER_MAX_BITS      8U

static const uint64_t fixed_seeds[SEED_COUNT] = {UINT64_C(0x20261018), UINT64_C(0x20261101),
                                                 UINT64_C(0x20260314)};

static const struct explore_limits settled_mixed_limits = {.max_value_changes = 0U,
                                                           .max_runs_per_case = RUN_LIMIT,
                                                           .prune_states = false,
                                                           .program_settles_unstable_bits = true,
                                                           .max_mixed_bytes = 1U,
                                                           .max_erase_deviations = 0U,
                                                           .hold_reads_until_released = false};

/* Outcome strings, sorted by their order. */
struct outcome_list {
    char (*items)[OUTCOME_BYTES];
    size_t count;
};

/* The runs of a walk: the outcome of each, its completed-unit count and whether its interrupted
 * byte was drawn as unstable. */
struct walk_runs {
    char (*outcomes)[OUTCOME_BYTES];
    uint32_t *completed;
    bool *unstable;
    size_t count;
};

/* The choice sequence of one run of a walk, as explore_case_watched reports it. */
struct recorded_run {
    uint32_t *choices;
    size_t count;
};

/* The runs of a walk as they are reported, in order. */
struct run_capture {
    struct recorded_run *runs;
    size_t count;
    size_t capacity;
};

/* The counts of one case explored with pruning off and on, for one fixed seed. */
struct pruning_row {
    uint64_t run_count;
    uint64_t pruned_run_count_with_pruning;
    uint64_t violating_run_count;
    uint64_t first_violation_run;
    uint64_t state_count;
};

void setUp(void)
{
}

void tearDown(void)
{
}

static struct scan_config boundary_scan_config(uint64_t seed)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = BOUNDARY_SECTOR_BYTES,
                           .sector_count = BOUNDARY_SECTOR_COUNT,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = seed,
        .choose_completed_units = true,
        .program_settles_unstable_bits = true,
        .max_mixed_bytes = 1U,
    };
    return config;
}

static void format_outcome(const char *rule, const char *details, char outcome[OUTCOME_BYTES])
{
    if (rule == NULL) {
        (void)snprintf(outcome, OUTCOME_BYTES, "none");
    } else {
        (void)snprintf(outcome, OUTCOME_BYTES, "%s %s", rule, details == NULL ? "" : details);
    }
}

static int compare_outcomes(const void *left, const void *right)
{
    return strcmp((const char *)left, (const char *)right);
}

static void outcome_list_create(struct outcome_list *list, size_t capacity)
{
    list->items = malloc((capacity == 0U ? 1U : capacity) * OUTCOME_BYTES);
    if (list->items == NULL) {
        TEST_FAIL_MESSAGE("out of memory for the outcomes of a case");
    }
    list->count = 0U;
}

static void outcome_list_sort(struct outcome_list *list)
{
    qsort(list->items, list->count, OUTCOME_BYTES, compare_outcomes);
}

static void outcome_list_destroy(struct outcome_list *list)
{
    free(list->items);
    list->items = NULL;
    list->count = 0U;
}

/* Writes to `distinct` the outcomes of the sorted `list` that differ from the one before them. */
static void outcome_list_distinct(const struct outcome_list *list, struct outcome_list *distinct)
{
    outcome_list_create(distinct, list->count);
    for (size_t index = 0U; index < list->count; ++index) {
        if (index == 0U || strcmp(list->items[index], list->items[index - 1U]) != 0) {
            (void)snprintf(distinct->items[distinct->count], OUTCOME_BYTES, "%s",
                           list->items[index]);
            ++distinct->count;
        }
    }
}

static size_t outcome_list_clean_count(const struct outcome_list *list)
{
    size_t clean = 0U;
    for (size_t index = 0U; index < list->count; ++index) {
        if (strcmp(list->items[index], "none") == 0) {
            ++clean;
        }
    }
    return clean;
}

static bool outcome_lists_equal(const struct outcome_list *left, const struct outcome_list *right)
{
    if (left->count != right->count) {
        return false;
    }
    for (size_t index = 0U; index < left->count; ++index) {
        if (strcmp(left->items[index], right->items[index]) != 0) {
            return false;
        }
    }
    return true;
}

static bool same_rule(const char *left, const char *right)
{
    if (left == NULL || right == NULL) {
        return left == right;
    }
    return strcmp(left, right) == 0;
}

static bool same_choices(const uint32_t *left, size_t left_count, const uint32_t *right,
                         size_t right_count)
{
    if (left_count != right_count) {
        return false;
    }
    return left_count == 0U || memcmp(left, right, left_count * sizeof(*left)) == 0;
}

/* Returns the number of eligible bits of the interrupted byte when `completed` units complete, and
 * stores the unit count of the program in `*units_out`. */
static size_t probe_eligible_bits(const struct scan_target *target,
                                  const struct scan_config *config, uint64_t cut,
                                  uint32_t completed, uint32_t *units_out)
{
    uint32_t value = completed;
    struct choice_driver *driver = NULL;
    struct scan_replay_result result = {0};
    const uint32_t *bounds = NULL;
    size_t bound_count = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(&value, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_torn_program_case(target, config, cut, driver, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_get_bounds(driver, &bounds, &bound_count));
    if (bounds == NULL) {
        TEST_FAIL_MESSAGE("the probe driver reports no bounds");
    }
    // cppcheck-suppress nullPointerRedundantCheck
    *units_out = bounds[0];
    choice_driver_destroy(driver);
    return bound_count - 1U;
}

/* Runs the eager torn program with the choices `values` and writes its outcome. */
static void eager_outcome(const struct scan_target *target, const struct scan_config *config,
                          uint64_t cut, const uint32_t *values, size_t count,
                          char outcome[OUTCOME_BYTES])
{
    struct choice_driver *driver = NULL;
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_torn_program_case(target, config, cut, driver, &result));
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    TEST_ASSERT_FALSE(choice_replay_rejected(driver));
    format_outcome(result.violation_rule, result.details, outcome);
    choice_driver_destroy(driver);
}

/* Writes the outcome of every eager pattern of the interrupted byte when `completed` units
 * complete to `eager`, sorted. The pattern of a bit is 0 for unchanged and 1 for programmed. */
static void collect_eager_for_count(const struct scan_target *target,
                                    const struct scan_config *config, uint64_t cut,
                                    uint32_t completed, struct outcome_list *eager)
{
    uint32_t units = 0U;
    const size_t bits = probe_eligible_bits(target, config, cut, completed, &units);
    uint32_t values[EAGER_MAX_BITS + 1U];
    size_t pattern_count = 0U;

    if (bits > EAGER_MAX_BITS) {
        TEST_FAIL_MESSAGE("an interrupted byte has more eligible bits than a byte");
    }
    pattern_count = (size_t)1U << bits;
    outcome_list_create(eager, pattern_count);
    for (size_t pattern = 0U; pattern < pattern_count; ++pattern) {
        values[0] = completed;
        for (size_t bit = 0U; bit < bits; ++bit) {
            values[bit + 1U] = (uint32_t)((pattern >> bit) & 1U);
        }
        eager_outcome(target, config, cut, values, bits + 1U, eager->items[pattern]);
    }
    eager->count = pattern_count;
    outcome_list_sort(eager);
}

static enum scan_status capture_begin_run(void *context, uint64_t run_number)
{
    (void)context;
    (void)run_number;
    return SCAN_STATUS_OK;
}

static void capture_operation(void *context, const struct fsim_device *device,
                              uint64_t operation_index, enum fsim_trace_operation operation,
                              uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    (void)context;
    (void)device;
    (void)operation_index;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
    (void)instance;
}

/* Makes room in `capture` for one more run. */
static void run_capture_reserve(struct run_capture *capture)
{
    struct recorded_run *grown = NULL;
    size_t capacity = 0U;

    if (capture->count < capture->capacity) {
        return;
    }
    capacity = capture->capacity == 0U ? 64U : capture->capacity * 2U;
    grown = realloc(capture->runs, capacity * sizeof(*grown));
    if (grown == NULL) {
        TEST_FAIL_MESSAGE("out of memory for the recorded runs");
    }
    capture->runs = grown;
    capture->capacity = capacity;
}

/* Appends a copy of the choice sequence of one run to `capture`. */
static void run_capture_append(struct run_capture *capture, const uint32_t *choices,
                               size_t choice_count)
{
    struct recorded_run *run = NULL;

    run_capture_reserve(capture);
    run = &capture->runs[capture->count];
    run->choices = malloc((choice_count == 0U ? 1U : choice_count) * sizeof(*run->choices));
    if (run->choices == NULL) {
        TEST_FAIL_MESSAGE("out of memory for a recorded run");
    }
    if (choice_count > 0U) {
        memcpy(run->choices, choices, choice_count * sizeof(*choices));
    }
    run->count = choice_count;
    ++capture->count;
}

static enum scan_status capture_end_run(void *context, uint64_t run_number, const uint32_t *choices,
                                        size_t choice_count)
{
    (void)run_number;
    run_capture_append(context, choices, choice_count);
    return SCAN_STATUS_OK;
}

static void capture_run_outcome(void *context, uint64_t run_number, bool pruned,
                                const char *violation_rule)
{
    (void)context;
    (void)run_number;
    (void)pruned;
    (void)violation_rule;
}

static void run_capture_release(struct run_capture *capture)
{
    for (size_t index = 0U; index < capture->count; ++index) {
        free(capture->runs[index].choices);
    }
    free(capture->runs);
    capture->runs = NULL;
    capture->count = 0U;
    capture->capacity = 0U;
}

/* Replays one run with the choices it took, as a deferred case, and writes its outcome. */
static void walk_run_outcome(const struct scan_target *target, const struct scan_config *config,
                             uint64_t cut, const uint32_t *choices, size_t choice_count,
                             char outcome[OUTCOME_BYTES])
{
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, choice_count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(target, config, cut, 0U, driver, NULL, &result));
    TEST_ASSERT_FALSE(result.choices_exhausted);
    format_outcome(result.violation_rule, result.details, outcome);
    choice_driver_destroy(driver);
}

static void walk_runs_allocate(struct walk_runs *runs, size_t count)
{
    const size_t capacity = count == 0U ? 1U : count;

    runs->outcomes = malloc(capacity * OUTCOME_BYTES);
    runs->completed = malloc(capacity * sizeof(*runs->completed));
    runs->unstable = malloc(capacity * sizeof(*runs->unstable));
    if (runs->outcomes == NULL || runs->completed == NULL || runs->unstable == NULL) {
        TEST_FAIL_MESSAGE("out of memory for the runs of a walk");
    }
    runs->count = count;
}

static void walk_runs_destroy(struct walk_runs *runs)
{
    free(runs->outcomes);
    free(runs->completed);
    free(runs->unstable);
    runs->outcomes = NULL;
    runs->completed = NULL;
    runs->unstable = NULL;
    runs->count = 0U;
}

/* Replays each run of `capture` and records its outcome, completed count and state draw in `runs`,
 * which holds one entry per run. */
static void walk_runs_fill(struct walk_runs *runs, const struct run_capture *capture,
                           const struct scan_target *target, const struct scan_config *config,
                           uint64_t cut)
{
    for (size_t run = 0U; run < capture->count; ++run) {
        const struct recorded_run *recorded = &capture->runs[run];

        TEST_ASSERT_EQUAL_UINT64(1U, (uint64_t)(recorded->count > 0U));
        runs->completed[run] = recorded->choices[0];
        runs->unstable[run] = recorded->count > WALK_STATE_INDEX &&
                              recorded->choices[WALK_STATE_INDEX] == WALK_STATE_UNSTABLE;
        walk_run_outcome(target, config, cut, recorded->choices, recorded->count,
                         runs->outcomes[run]);
    }
}

/* Walks the case with the settled, mixed model and records each run in `runs`. */
static void walk_runs_collect(const struct scan_target *target, const struct scan_config *config,
                              uint64_t cut, struct walk_runs *runs)
{
    struct scan_preload_plan plan = {false, 0U};
    struct run_capture capture = {NULL, 0U, 0U};
    struct explore_run_watch watch = {capture_begin_run, capture_operation, capture_end_run,
                                      capture_run_outcome, &capture};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, config, &plan));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        explore_case_watched(target, config, &plan, cut, &settled_mixed_limits, &watch, &result));
    TEST_ASSERT_TRUE(result.complete);
    walk_runs_allocate(runs, capture.count);
    walk_runs_fill(runs, &capture, target, config, cut);
    explore_case_result_destroy(&result);
    run_capture_release(&capture);
}

/* Writes the outcomes of the runs with the completed count `completed` to `list`, sorted. With
 * `patterns_only`, the runs whose state draw was unstable are left out. */
static void outcomes_of_count(const struct walk_runs *runs, uint32_t completed, bool patterns_only,
                              struct outcome_list *list)
{
    outcome_list_create(list, runs->count);
    for (size_t run = 0U; run < runs->count; ++run) {
        if (runs->completed[run] == completed && !(patterns_only && runs->unstable[run])) {
            (void)snprintf(list->items[list->count], OUTCOME_BYTES, "%s", runs->outcomes[run]);
            ++list->count;
        }
    }
    outcome_list_sort(list);
}

/* Checks the completed count `completed` of the case: the eager patterns of that count against the
 * walk's runs with that count. */
static void expect_count_matches_eager_patterns(const struct scan_target *target,
                                                const struct scan_config *config, uint64_t cut,
                                                uint32_t completed, const struct walk_runs *runs,
                                                bool walk_draws_interrupted_byte)
{
    struct outcome_list eager = {NULL, 0U};
    struct outcome_list walk_all = {NULL, 0U};
    struct outcome_list walk_patterns = {NULL, 0U};
    struct outcome_list eager_distinct = {NULL, 0U};
    struct outcome_list walk_distinct = {NULL, 0U};

    collect_eager_for_count(target, config, cut, completed, &eager);
    outcomes_of_count(runs, completed, false, &walk_all);
    outcomes_of_count(runs, completed, true, &walk_patterns);
    outcome_list_distinct(&eager, &eager_distinct);
    outcome_list_distinct(&walk_all, &walk_distinct);
    TEST_ASSERT_TRUE(outcome_lists_equal(&eager_distinct, &walk_distinct));
    if (walk_draws_interrupted_byte) {
        TEST_ASSERT_TRUE(outcome_lists_equal(&eager, &walk_patterns));
    } else {
        TEST_ASSERT_EQUAL_UINT64(1U, (uint64_t)walk_patterns.count);
        TEST_ASSERT_EQUAL_UINT64((uint64_t)eager.count, (uint64_t)outcome_list_clean_count(&eager));
    }
    outcome_list_destroy(&eager);
    outcome_list_destroy(&walk_all);
    outcome_list_destroy(&walk_patterns);
    outcome_list_destroy(&eager_distinct);
    outcome_list_destroy(&walk_distinct);
}

/* Checks every completed count of the case `cut` of `target`, for every fixed seed. The walk draws
 * the state of the interrupted byte for `walk_draws_interrupted_byte`, which the lookup of the
 * store reads; otherwise the walk has one run per count and the eager patterns are all clean. */
static void expect_walk_matches_eager_patterns(const struct scan_target *target, uint64_t cut,
                                               bool walk_draws_interrupted_byte)
{
    for (size_t seed_index = 0U; seed_index < SEED_COUNT; ++seed_index) {
        const struct scan_config config = boundary_scan_config(fixed_seeds[seed_index]);
        struct walk_runs runs = {NULL, NULL, NULL, 0U};
        uint32_t units = 0U;

        (void)probe_eligible_bits(target, &config, cut, 0U, &units);
        walk_runs_collect(target, &config, cut, &runs);
        for (uint32_t completed = 0U; completed < units; ++completed) {
            expect_count_matches_eager_patterns(target, &config, cut, completed, &runs,
                                                walk_draws_interrupted_byte);
        }
        walk_runs_destroy(&runs);
    }
}

static void test_two_program_store_walk_matches_eager_patterns_at_both_programs(void)
{
    expect_walk_matches_eager_patterns(&boundary_two_program_target, 13U, true);
    expect_walk_matches_eager_patterns(&boundary_two_program_target, 14U, true);
}

static void test_marker_first_store_walk_matches_eager_patterns_at_its_record(void)
{
    expect_walk_matches_eager_patterns(&boundary_marker_first_target, 12U, true);
}

static void test_double_read_store_walk_matches_eager_patterns_at_body_and_marker(void)
{
    expect_walk_matches_eager_patterns(&boundary_double_read_target, 13U, false);
    expect_walk_matches_eager_patterns(&boundary_double_read_target, 14U, true);
}

static void test_repair_store_walk_matches_eager_patterns_at_body_and_marker(void)
{
    expect_walk_matches_eager_patterns(&boundary_repair_target, 13U, false);
    expect_walk_matches_eager_patterns(&boundary_repair_target, 14U, true);
}

/* Checks the counts of an exploration with pruning off (`off`) or on (`on`) against `row`. */
static void expect_pruning_counts(const struct explore_case_result *off,
                                  const struct explore_case_result *on,
                                  const struct pruning_row *row)
{
    TEST_ASSERT_TRUE(off->complete);
    TEST_ASSERT_TRUE(on->complete);
    TEST_ASSERT_EQUAL_UINT64(row->run_count, off->run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, off->pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(row->run_count, on->run_count);
    TEST_ASSERT_EQUAL_UINT64(row->pruned_run_count_with_pruning, on->pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(row->violating_run_count, off->violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(row->violating_run_count, on->violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(row->first_violation_run, off->first_violation_run);
    TEST_ASSERT_EQUAL_UINT64(row->first_violation_run, on->first_violation_run);
    TEST_ASSERT_EQUAL_UINT64(row->state_count, off->state_count);
    TEST_ASSERT_EQUAL_UINT64(row->state_count, on->state_count);
}

/* Checks that the first violation of an exploration with pruning off (`off`) and on (`on`) has the
 * same rule and choices. */
static void expect_pruning_first_violation(const struct explore_case_result *off,
                                           const struct explore_case_result *on)
{
    TEST_ASSERT_TRUE(same_rule(off->violation_rule, on->violation_rule));
    TEST_ASSERT_TRUE(same_choices(off->violation_choices, off->violation_choice_count,
                                  on->violation_choices, on->violation_choice_count));
}

/* Explores the case `cut` with pruning off and on, for each fixed seed in order, and expects the
 * counts of `rows`, one per seed. Both explorations complete, find the same first violation with
 * the same rule and choices, and count the same violating runs. */
static void expect_pruning_keeps_the_first_violation(const struct scan_target *target, uint64_t cut,
                                                     const struct pruning_row rows[SEED_COUNT])
{
    for (size_t seed_index = 0U; seed_index < SEED_COUNT; ++seed_index) {
        const struct scan_config config = boundary_scan_config(fixed_seeds[seed_index]);
        struct explore_limits unpruned = settled_mixed_limits;
        struct explore_limits pruned = settled_mixed_limits;
        struct explore_case_result off = {0};
        struct explore_case_result on = {0};

        pruned.prune_states = true;
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_case(target, &config, cut, &unpruned, &off));
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_case(target, &config, cut, &pruned, &on));
        expect_pruning_counts(&off, &on, &rows[seed_index]);
        expect_pruning_first_violation(&off, &on);
        explore_case_result_destroy(&off);
        explore_case_result_destroy(&on);
    }
}

/* The marker-first store at the case 12 violates under the settled, mixed model. Pruning stops 4
 * of its runs for each seed. The seed changes the record that the update writes, so each seed has
 * its own counts. */
static void test_pruning_keeps_the_first_violation_on_the_marker_first_store(void)
{
    static const struct pruning_row rows[SEED_COUNT] = {{2202U, 4U, 1584U, 490U, 614U},
                                                        {2200U, 4U, 1582U, 490U, 614U},
                                                        {2076U, 4U, 1522U, 426U, 550U}};

    expect_pruning_keeps_the_first_violation(&boundary_marker_first_target, 12U, rows);
}

/* The repair store at the case 14 has no violation under the settled, mixed model, so pruning
 * keeps the clean outcome and stops 255 of its 258 runs. */
static void test_pruning_keeps_the_clean_outcome_on_the_repair_store(void)
{
    static const struct pruning_row rows[SEED_COUNT] = {
        {258U, 255U, 0U, 0U, 3U}, {258U, 255U, 0U, 0U, 3U}, {258U, 255U, 0U, 0U, 3U}};

    expect_pruning_keeps_the_first_violation(&boundary_repair_target, 14U, rows);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_two_program_store_walk_matches_eager_patterns_at_both_programs);
    RUN_TEST(test_marker_first_store_walk_matches_eager_patterns_at_its_record);
    RUN_TEST(test_double_read_store_walk_matches_eager_patterns_at_body_and_marker);
    RUN_TEST(test_repair_store_walk_matches_eager_patterns_at_body_and_marker);
    RUN_TEST(test_pruning_keeps_the_first_violation_on_the_marker_first_store);
    RUN_TEST(test_pruning_keeps_the_clean_outcome_on_the_repair_store);
    return UNITY_END();
}
