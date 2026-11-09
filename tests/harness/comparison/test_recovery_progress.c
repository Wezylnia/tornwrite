/* The recovery progress measure of the comparison, on the flashkv adapter. Each recovery is a mount
 * and the probe write; the reference recovery runs without a cut, each interrupted recovery is cut
 * after the reference's flash operations divided by the budget divisor, rounded up, and a last
 * recovery runs without a cut. With the divisor one, the budget is the whole reference recovery,
 * which then finishes before its cut.
 * The flashkv open reads its sectors before it writes, so a cut at half its work interrupts it
 * before any program, and the next open does the same work again.
 * Two documented statuses are not reached: NO_MEMORY needs a failed host allocation, and
 * COUNTER_OVERFLOW a flash operation counter within one budget of UINT64_MAX, which a run of this
 * size does not approach. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <comparison/comparison.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/board.h>
#include <scan/scan.h>

#include "unity.h"

/* The first seed of the standard workload and the shape of the comparison workload. */
#define TEST_SEED             UINT64_C(0x4D2A7C91)
#define TEST_KEY_COUNT        24U
#define TEST_SECTOR_BYTES     4096U
#define TEST_SECTOR_COUNT     16U
#define TEST_OPERATION_COUNT  60U
#define TEST_RESTART_INTERVAL 50U
/* The open writes the session's snapshot into a new sector, so the probe put appends its
 * OPERATIONS record and its COMMIT there: two program calls and no read
 * (docs/disk-format.md, "Write protocol", points 1 and 3). */
#define TEST_PROBE_OPERATION_COUNT 2U
/* More flash operations than the whole measured run does. */
#define TEST_OPERATIONS_PAST_THE_RUN UINT64_C(1000000)
/* The last cut position of this workload that holds a put. Position 16 searches from operation
 * floor(16 * 60 / 17) = 56, and operations 56 to 59 of the seed are two deletes and two gets of
 * absent keys, so neither measure has a step to cut there (comparison_find_cut_step). */
#define TEST_LAST_POSITION_WITH_A_PUT 15U
/* The size of a failure message that names a cut position. */
#define TEST_MESSAGE_BYTES 32U
/* The byte that fills an outcome before a call that must leave it unchanged. */
#define TEST_UNTOUCHED_BYTE 0xA5

static struct comparison_config config;
static struct comparison_library library;
static struct comparison_run run;
static struct comparison_recovery_progress progress;

void setUp(void)
{
    const struct fsim_board *board = fsim_board_find("esp32-spi-nor");

    memset(&config, 0, sizeof(config));
    memset(&run, 0, sizeof(run));
    memset(&progress, 0, sizeof(progress));
    config.geometry = (struct fsim_geometry){.sector_size_bytes = TEST_SECTOR_BYTES,
                                             .sector_count = TEST_SECTOR_COUNT,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    config.profile = fsim_profile_generic_nor;
    config.profile.program_page_bytes = 0U;
    config.profile.endurance_erases = board->profile.endurance_erases;
    config.timing = board->timing;
    config.workload_seed = TEST_SEED;
    config.key_count = TEST_KEY_COUNT;
    config.operation_count = TEST_OPERATION_COUNT;
    config.restart_interval = TEST_RESTART_INTERVAL;
    library.target = flashkv_scan_target();
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
}

void tearDown(void)
{
    comparison_run_destroy(&run);
}

static void measure_progress_with_divisor(uint32_t position, uint32_t interruption_count,
                                          uint32_t budget_divisor)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_recovery_progress(
                                                &config, &library, &run, position,
                                                interruption_count, budget_divisor, &progress));
}

static void measure_progress(uint32_t position, uint32_t interruption_count)
{
    measure_progress_with_divisor(position, interruption_count, COMPARISON_PROGRESS_BUDGET_DIVISOR);
}

static void fill_progress(void)
{
    memset(&progress, TEST_UNTOUCHED_BYTE, sizeof(progress));
}

static void expect_progress_untouched(void)
{
    struct comparison_recovery_progress untouched;

    memset(&untouched, TEST_UNTOUCHED_BYTE, sizeof(untouched));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &progress, sizeof(progress));
}

static void expect_same_work(const struct comparison_work *expected,
                             const struct comparison_work *actual)
{
    TEST_ASSERT_EQUAL_UINT64(expected->operation_count, actual->operation_count);
    TEST_ASSERT_EQUAL_UINT64(expected->flash.erase_count, actual->flash.erase_count);
    TEST_ASSERT_EQUAL_UINT64(expected->flash.program_count, actual->flash.program_count);
    TEST_ASSERT_EQUAL_UINT64(expected->flash.program_bytes, actual->flash.program_bytes);
    TEST_ASSERT_EQUAL_UINT64(expected->flash.read_count, actual->flash.read_count);
    TEST_ASSERT_EQUAL_UINT64(expected->flash.read_bytes, actual->flash.read_bytes);
    TEST_ASSERT_EQUAL_UINT64(expected->simulated_time_ns, actual->simulated_time_ns);
}

/* The outcome of a call whose reference recovery failed: the arguments of the call, and zero in
 * every other field. */
static void expect_arguments_only(uint32_t position, uint32_t interruption_count,
                                  uint32_t budget_divisor)
{
    const struct comparison_work zero = {0};

    TEST_ASSERT_EQUAL_UINT32(position, progress.cut_position);
    TEST_ASSERT_EQUAL_UINT64(0U, progress.step_index);
    TEST_ASSERT_EQUAL_UINT64(0U, progress.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT32(interruption_count, progress.interruption_count);
    TEST_ASSERT_EQUAL_UINT32(budget_divisor, progress.budget_divisor);
    expect_same_work(&zero, &progress.reference_work);
    TEST_ASSERT_EQUAL_UINT64(0U, progress.budget_operation_count);
    TEST_ASSERT_EQUAL_UINT32(0U, progress.interrupted_count);
    expect_same_work(&zero, &progress.interrupted_work);
    TEST_ASSERT_FALSE(progress.finished_within_budget);
    expect_same_work(&zero, &progress.final_work);
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK, progress.mount_status);
    TEST_ASSERT_FALSE(progress.probed);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, progress.probe_status);
}

void test_progress_cuts_the_put_that_the_recovery_measure_cuts_at_each_position(void)
{
    struct comparison_recovery recovery;
    char message[TEST_MESSAGE_BYTES];

    for (uint32_t position = 1U; position <= TEST_LAST_POSITION_WITH_A_PUT; ++position) {
        (void)snprintf(message, sizeof(message), "position %u", (unsigned)position);
        TEST_ASSERT_EQUAL_MESSAGE(
            COMPARISON_STATUS_OK,
            comparison_measure_recovery(&config, &library, &run, position, &recovery), message);
        measure_progress(position, 1U);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(position, progress.cut_position, message);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(recovery.step_index, progress.step_index, message);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(recovery.cut_operation_index, progress.cut_operation_index,
                                         message);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(1U, progress.interruption_count, message);
    }
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_NO_CUT_STEP,
                      comparison_measure_recovery(&config, &library, &run,
                                                  COMPARISON_CUT_POSITION_COUNT, &recovery));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_NO_CUT_STEP,
                      comparison_measure_recovery_progress(&config, &library, &run,
                                                           COMPARISON_CUT_POSITION_COUNT, 1U, 2U,
                                                           &progress));
}

void test_reference_recovery_is_the_mount_and_the_probe_write(void)
{
    struct comparison_recovery recovery;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_recovery(&config, &library, &run, 1U, &recovery));
    measure_progress(1U, 1U);
    /* The recovery measure counts the mount only; the probe write adds its own operations. */
    TEST_ASSERT_EQUAL_UINT64(TEST_PROBE_OPERATION_COUNT,
                             progress.reference_work.operation_count -
                                 recovery.recovery_work.operation_count);
}

void test_budget_of_the_default_divisor_is_half_the_reference_operations(void)
{
    measure_progress(1U, 1U);
    TEST_ASSERT_EQUAL_UINT32(2U, progress.budget_divisor);
    /* The reference recovery of this cut does an even number of operations; the test of the
     * divisor three covers the rounding. */
    TEST_ASSERT_EQUAL_UINT64(progress.reference_work.operation_count / 2U,
                             progress.budget_operation_count);
}

void test_budget_is_the_reference_operations_divided_by_the_divisor_rounded_up(void)
{
    measure_progress_with_divisor(1U, 1U, 3U);
    TEST_ASSERT_EQUAL_UINT32(3U, progress.budget_divisor);
    TEST_ASSERT_EQUAL_UINT64((progress.reference_work.operation_count + 2U) / 3U,
                             progress.budget_operation_count);
}

void test_budget_of_the_whole_reference_lets_the_first_recovery_finish(void)
{
    measure_progress_with_divisor(1U, 2U, 1U);
    TEST_ASSERT_EQUAL_UINT64(progress.reference_work.operation_count,
                             progress.budget_operation_count);
    TEST_ASSERT_TRUE(progress.finished_within_budget);
    TEST_ASSERT_EQUAL_UINT32(0U, progress.interrupted_count);
    TEST_ASSERT_EQUAL_UINT64(0U, progress.interrupted_work.operation_count);
    expect_same_work(&progress.reference_work, &progress.final_work);
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK, progress.mount_status);
    TEST_ASSERT_TRUE(progress.probed);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, progress.probe_status);
}

void test_each_interrupted_recovery_does_exactly_its_budget(void)
{
    measure_progress(1U, 4U);
    TEST_ASSERT_EQUAL_UINT32(4U, progress.interrupted_count);
    TEST_ASSERT_FALSE(progress.finished_within_budget);
    TEST_ASSERT_EQUAL_UINT64(4U * progress.budget_operation_count,
                             progress.interrupted_work.operation_count);
}

/* Adds the work `work` to `sum`, field by field. */
static void add_work(struct comparison_work *sum, const struct comparison_work *work)
{
    sum->operation_count += work->operation_count;
    sum->flash.erase_count += work->flash.erase_count;
    sum->flash.program_count += work->flash.program_count;
    sum->flash.program_bytes += work->flash.program_bytes;
    sum->flash.read_count += work->flash.read_count;
    sum->flash.read_bytes += work->flash.read_bytes;
    sum->simulated_time_ns += work->simulated_time_ns;
}

void test_interrupted_works_each_hold_one_budget_and_sum_to_the_interrupted_work(void)
{
    struct comparison_work summed = {0};
    char message[TEST_MESSAGE_BYTES];

    measure_progress(1U, 4U);
    TEST_ASSERT_EQUAL_UINT32(4U, progress.interrupted_count);
    for (uint32_t index = 0U; index < progress.interrupted_count; ++index) {
        (void)snprintf(message, sizeof(message), "recovery %u", (unsigned)index);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(progress.budget_operation_count,
                                         progress.interrupted_works[index].operation_count,
                                         message);
        add_work(&summed, &progress.interrupted_works[index]);
    }
    expect_same_work(&progress.interrupted_work, &summed);
}

void test_flashkv_open_cut_while_reading_leaves_the_next_recovery_unchanged(void)
{
    measure_progress(1U, 2U);
    TEST_ASSERT_EQUAL_UINT64(0U, progress.interrupted_work.flash.erase_count);
    TEST_ASSERT_EQUAL_UINT64(0U, progress.interrupted_work.flash.program_count);
    expect_same_work(&progress.reference_work, &progress.final_work);
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK, progress.mount_status);
    TEST_ASSERT_TRUE(progress.probed);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, progress.probe_status);
}

void test_zero_interruptions_give_the_reference_recovery(void)
{
    measure_progress(1U, 0U);
    TEST_ASSERT_EQUAL_UINT32(0U, progress.interrupted_count);
    TEST_ASSERT_EQUAL_UINT64(0U, progress.interrupted_work.operation_count);
    TEST_ASSERT_FALSE(progress.finished_within_budget);
    expect_same_work(&progress.reference_work, &progress.final_work);
}

void test_largest_interruption_count_is_accepted_and_one_more_is_rejected(void)
{
    measure_progress(1U, COMPARISON_PROGRESS_MAX_INTERRUPTIONS);
    TEST_ASSERT_EQUAL_UINT32(COMPARISON_PROGRESS_MAX_INTERRUPTIONS, progress.interrupted_count);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_recovery_progress(
                          &config, &library, &run, 1U, COMPARISON_PROGRESS_MAX_INTERRUPTIONS + 1U,
                          2U, &progress));
}

void test_invalid_cut_position_null_arguments_and_a_zero_divisor_are_rejected(void)
{
    fill_progress();
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_measure_recovery_progress(&config, &library, &run, 0U, 1U, 2U, &progress));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_measure_recovery_progress(&config, &library, &run, 17U, 1U, 2U, &progress));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_measure_recovery_progress(NULL, &library, &run, 1U, 1U, 2U, &progress));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_measure_recovery_progress(&config, NULL, &run, 1U, 1U, 2U, &progress));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_measure_recovery_progress(&config, &library, NULL, 1U, 1U, 2U, &progress));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_measure_recovery_progress(&config, &library, &run, 1U, 1U, 2U, NULL));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_measure_recovery_progress(&config, &library, &run, 1U, 1U, 0U, &progress));
    expect_progress_untouched();
}

void test_run_without_a_cut_step_is_rejected_and_leaves_the_outcome_unchanged(void)
{
    run.step_count = 0U;
    fill_progress();
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_NO_CUT_STEP,
        comparison_measure_recovery_progress(&config, &library, &run, 1U, 1U, 2U, &progress));
    expect_progress_untouched();
}

void test_replay_that_answers_differently_from_the_run_fails_with_an_io_error(void)
{
    /* The first step of the seed's workload is a get on the empty store; the replay before the
     * cut repeats it and gets NOT_FOUND, not the status recorded here. */
    TEST_ASSERT_EQUAL(COMPARISON_STEP_GET, run.steps[0].kind);
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND, run.steps[0].status);
    run.steps[0].status = KV_STATUS_OK;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_IO_ERROR,
        comparison_measure_recovery_progress(&config, &library, &run, 1U, 2U, 3U, &progress));
    expect_arguments_only(1U, 2U, 3U);
}

void test_cut_that_does_not_interrupt_the_put_fails_with_a_device_error(void)
{
    size_t cut_step = 0U;

    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_OK,
        comparison_find_cut_step(run.steps, run.step_count, config.operation_count, 1U, &cut_step));
    run.steps[cut_step].first_operation += TEST_OPERATIONS_PAST_THE_RUN;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_DEVICE_ERROR,
        comparison_measure_recovery_progress(&config, &library, &run, 1U, 4U, 2U, &progress));
    expect_arguments_only(1U, 4U, 2U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_progress_cuts_the_put_that_the_recovery_measure_cuts_at_each_position);
    RUN_TEST(test_reference_recovery_is_the_mount_and_the_probe_write);
    RUN_TEST(test_budget_of_the_default_divisor_is_half_the_reference_operations);
    RUN_TEST(test_budget_is_the_reference_operations_divided_by_the_divisor_rounded_up);
    RUN_TEST(test_budget_of_the_whole_reference_lets_the_first_recovery_finish);
    RUN_TEST(test_each_interrupted_recovery_does_exactly_its_budget);
    RUN_TEST(test_interrupted_works_each_hold_one_budget_and_sum_to_the_interrupted_work);
    RUN_TEST(test_flashkv_open_cut_while_reading_leaves_the_next_recovery_unchanged);
    RUN_TEST(test_zero_interruptions_give_the_reference_recovery);
    RUN_TEST(test_largest_interruption_count_is_accepted_and_one_more_is_rejected);
    RUN_TEST(test_invalid_cut_position_null_arguments_and_a_zero_divisor_are_rejected);
    RUN_TEST(test_run_without_a_cut_step_is_rejected_and_leaves_the_outcome_unchanged);
    RUN_TEST(test_replay_that_answers_differently_from_the_run_fails_with_an_io_error);
    RUN_TEST(test_cut_that_does_not_interrupt_the_put_fails_with_a_device_error);
    return UNITY_END();
}
