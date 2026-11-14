/* Statuses that no test returns: NO_MEMORY, from the host allocations of the cut state and of its
 * driver; DEVICE_ERROR, from the check that the preparation drew no choice, which no scan profile
 * makes, since none has an endurance, and from a device that refuses an arm it is due to take; and
 * IO_ERROR, from a replayed program that the device refuses, which the simulator does not make
 * refuse on an armed cut. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* The layout of the deferred checks of test_deferred_case.c. The update of this configuration
 * makes operations 30 to 217 of the flash, and its programs are 33, 193 and 216. Operation 105 is
 * its erase. */
static const struct scan_config cut_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

/* The same configuration, with the completed units of each torn program drawn from the run's
 * choices. */
static const struct scan_config cut_config_chosen_units = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
    .choose_completed_units = true,
};

static const struct scan_preload_plan no_preload_plan = {.reached = true, .filler_put_count = 0U};

/* The draws of the runs: each sequence is the prefix of one run's choices. */
static const uint32_t no_draws[1] = {0U};
static const uint32_t first_state_draws[3] = {1U, 1U, 0U};
static const uint32_t second_state_draws[4] = {2U, 0U, 1U, 0U};
static const uint32_t unstable_draws[6] = {2U, 2U, 0U, 1U, 1U, 0U};

static const uint32_t *const draw_sequences[] = {no_draws, first_state_draws, second_state_draws,
                                                 unstable_draws};
static const size_t draw_counts[] = {0U, 3U, 4U, 6U};
static const size_t draw_sequence_count = sizeof(draw_sequences) / sizeof(draw_sequences[0]);

/* With chosen units, the first draw of a run is its completed-unit count, which must lie below the
 * unit count of the program, so these sequences start with 0. */
static const uint32_t chosen_first_draws[3] = {0U, 1U, 0U};
static const uint32_t chosen_second_draws[5] = {0U, 1U, 1U, 0U, 1U};
static const uint32_t *const chosen_draw_sequences[] = {no_draws, chosen_first_draws,
                                                        chosen_second_draws};
static const size_t chosen_draw_counts[] = {0U, 3U, 5U};
static const size_t chosen_draw_sequence_count =
    sizeof(chosen_draw_sequences) / sizeof(chosen_draw_sequences[0]);

void setUp(void)
{
}

void tearDown(void)
{
}

/* Records the calls that a run makes to its checkpoint. */
struct checkpoint_record {
    uint32_t calls;
    bool stop;
    bool present;
    uint64_t digest;
    size_t value_length;
};

static bool record_checkpoint(void *context, uint64_t flash_digest, uint64_t first_values_digest,
                              const uint8_t *value, size_t value_length, bool present)
{
    struct checkpoint_record *record = context;
    (void)first_values_digest;
    (void)value;
    ++record->calls;
    record->digest = flash_digest;
    record->value_length = value_length;
    record->present = present;
    return !record->stop;
}

static void assert_same_checkpoints(const struct checkpoint_record *expected,
                                    const struct checkpoint_record *actual)
{
    TEST_ASSERT_EQUAL_UINT32(expected->calls, actual->calls);
    TEST_ASSERT_EQUAL_UINT64(expected->digest, actual->digest);
    TEST_ASSERT_EQUAL_UINT(expected->value_length, actual->value_length);
    TEST_ASSERT_EQUAL_INT(expected->present, actual->present);
}

/* Checks that `actual` holds the outcome of `expected`, field by field, and the same draws. */
static void assert_same_result(const struct scan_deferred_result *expected,
                               const struct scan_deferred_result *actual)
{
    if (expected->violation_rule == NULL) {
        TEST_ASSERT_NULL(actual->violation_rule);
    } else {
        TEST_ASSERT_EQUAL_STRING(expected->violation_rule, actual->violation_rule);
    }
    if (expected->details == NULL) {
        TEST_ASSERT_NULL(actual->details);
    } else {
        TEST_ASSERT_EQUAL_STRING(expected->details, actual->details);
    }
    TEST_ASSERT_EQUAL_INT(expected->stopped, actual->stopped);
    TEST_ASSERT_EQUAL_INT(expected->choices_exhausted, actual->choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(expected->completed_unit_count, actual->completed_unit_count);
    TEST_ASSERT_EQUAL_UINT64(expected->operations_after_checkpoint,
                             actual->operations_after_checkpoint);
    TEST_ASSERT_EQUAL_UINT64(expected->settled_byte_count, actual->settled_byte_count);
}

/* Checks that the driver `actual` recorded the same values as `expected`. */
static void assert_same_recorded_choices(const struct choice_driver *expected,
                                         const struct choice_driver *actual)
{
    const uint32_t *expected_values = NULL;
    const uint32_t *actual_values = NULL;
    size_t expected_count = 0U;
    size_t actual_count = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(expected, &expected_values, &expected_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(actual, &actual_values, &actual_count));
    TEST_ASSERT_EQUAL_UINT(expected_count, actual_count);
    for (size_t index = 0U; index < expected_count; ++index) {
        TEST_ASSERT_EQUAL_UINT32(expected_values[index], actual_values[index]);
    }
}

/* Runs the per-run path once with the draws `values` and fills `result_out` and `checkpoint_out`.
 */
static void run_per_run_path(uint64_t cut, const struct scan_config *config, const uint32_t *values,
                             size_t value_count, bool stop, struct scan_deferred_result *result_out,
                             struct checkpoint_record *checkpoint_out,
                             struct choice_driver **driver_out)
{
    struct choice_driver *driver = NULL;
    struct checkpoint_record record = {0U, stop, false, 0U, 0U};
    const struct scan_checkpoint checkpoint = {.continue_case = record_checkpoint,
                                               .context = &record,
                                               .settle_read_unstable_bytes = false};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(values, value_count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(littlefs_scan_target(), config, cut, 1U, driver,
                                                 &checkpoint, result_out));
    *checkpoint_out = record;
    *driver_out = driver;
}

/* Runs the cut `cut_state` once with the draws `values`, and fills `result_out` and
 * `checkpoint_out`, as run_per_run_path does. */
static void run_cut(struct scan_deferred_cut *cut_state, const uint32_t *values, size_t value_count,
                    bool stop, struct scan_deferred_result *result_out,
                    struct checkpoint_record *checkpoint_out, struct choice_driver **driver_out)
{
    struct choice_driver *driver = NULL;
    struct checkpoint_record record = {0U, stop, false, 0U, 0U};
    const struct scan_checkpoint checkpoint = {.continue_case = record_checkpoint,
                                               .context = &record,
                                               .settle_read_unstable_bytes = false};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(values, value_count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_deferred_cut_run(cut_state, driver, &checkpoint, result_out));
    *checkpoint_out = record;
    *driver_out = driver;
}

/* Compares every draw sequence of `config` at `cut`: the per-run path and the cut state, which
 * serves all the runs in turn, must give the same outcome, the same checkpoint calls and the same
 * recorded choices. */
static void assert_cut_matches_per_run_path(uint64_t cut, const struct scan_config *config,
                                            const uint32_t *const *sequences, const size_t *counts,
                                            size_t sequence_count)
{
    struct scan_deferred_cut *cut_state = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_deferred_cut_create(littlefs_scan_target(), config, &no_preload_plan,
                                                   cut, 1U, &cut_state));
    for (size_t sequence = 0U; sequence < sequence_count; ++sequence) {
        struct scan_deferred_result expected = {0};
        struct scan_deferred_result actual = {0};
        struct checkpoint_record expected_checkpoint = {0};
        struct checkpoint_record actual_checkpoint = {0};
        struct choice_driver *expected_driver = NULL;
        struct choice_driver *actual_driver = NULL;

        run_per_run_path(cut, config, sequences[sequence], counts[sequence], false, &expected,
                         &expected_checkpoint, &expected_driver);
        run_cut(cut_state, sequences[sequence], counts[sequence], false, &actual,
                &actual_checkpoint, &actual_driver);
        assert_same_result(&expected, &actual);
        assert_same_checkpoints(&expected_checkpoint, &actual_checkpoint);
        assert_same_recorded_choices(expected_driver, actual_driver);
        choice_driver_destroy(expected_driver);
        choice_driver_destroy(actual_driver);
    }
    scan_deferred_cut_destroy(cut_state);
}

static void test_cut_run_gives_the_outcome_of_the_per_run_path_for_each_draw_sequence(void)
{
    assert_cut_matches_per_run_path(33U, &cut_config, draw_sequences, draw_counts,
                                    draw_sequence_count);
    assert_cut_matches_per_run_path(216U, &cut_config, draw_sequences, draw_counts,
                                    draw_sequence_count);
}

static void test_cut_run_gives_the_outcome_of_the_per_run_path_with_chosen_units(void)
{
    assert_cut_matches_per_run_path(33U, &cut_config_chosen_units, chosen_draw_sequences,
                                    chosen_draw_counts, chosen_draw_sequence_count);
    assert_cut_matches_per_run_path(193U, &cut_config_chosen_units, chosen_draw_sequences,
                                    chosen_draw_counts, chosen_draw_sequence_count);
}

static void test_cut_run_stops_where_the_per_run_path_stops(void)
{
    struct scan_deferred_cut *cut_state = NULL;
    struct scan_deferred_result expected = {0};
    struct scan_deferred_result actual = {0};
    struct checkpoint_record expected_checkpoint = {0};
    struct checkpoint_record actual_checkpoint = {0};
    struct choice_driver *expected_driver = NULL;
    struct choice_driver *actual_driver = NULL;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_deferred_cut_create(littlefs_scan_target(), &cut_config,
                                                   &no_preload_plan, 33U, 1U, &cut_state));
    run_per_run_path(33U, &cut_config, first_state_draws, 3U, true, &expected, &expected_checkpoint,
                     &expected_driver);
    run_cut(cut_state, first_state_draws, 3U, true, &actual, &actual_checkpoint, &actual_driver);
    assert_same_result(&expected, &actual);
    assert_same_checkpoints(&expected_checkpoint, &actual_checkpoint);
    TEST_ASSERT_EQUAL_UINT32(1U, actual_checkpoint.calls);
    choice_driver_destroy(expected_driver);
    choice_driver_destroy(actual_driver);
    scan_deferred_cut_destroy(cut_state);
}

/* A cut is refused below the preload's last operation, at an operation that is not a program, and
 * after the last operation of the update. */
static void test_cut_is_refused_where_the_per_run_path_refuses(void)
{
    const uint64_t refused[] = {29U, 105U, 218U};
    for (size_t index = 0U; index < sizeof(refused) / sizeof(refused[0]); ++index) {
        struct scan_deferred_cut *cut_state = NULL;
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                              scan_deferred_cut_create(littlefs_scan_target(), &cut_config,
                                                       &no_preload_plan, refused[index], 1U,
                                                       &cut_state));
        TEST_ASSERT_NULL(cut_state);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cut_run_gives_the_outcome_of_the_per_run_path_for_each_draw_sequence);
    RUN_TEST(test_cut_run_gives_the_outcome_of_the_per_run_path_with_chosen_units);
    RUN_TEST(test_cut_run_stops_where_the_per_run_path_stops);
    RUN_TEST(test_cut_is_refused_where_the_per_run_path_refuses);
    return UNITY_END();
}
