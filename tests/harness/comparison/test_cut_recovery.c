/* The cut recovery of the comparison, on the flashkv adapter. A clean cut at the middle flash
 * operation of a successful put fails that put with an I/O error; the recovery then mounts the
 * flash that the cut left and accepts a write. The cut step is the one that
 * comparison_find_cut_step picks from the measured run. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <comparison/comparison.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/board.h>
#include <scan/scan.h>

#include "unity.h"

/* The first seed of the standard workload and the shape of the comparison workload. */
#define TEST_SEED                 UINT64_C(0x4D2A7C91)
#define TEST_KEY_COUNT            24U
#define TEST_SECTOR_BYTES         4096U
#define TEST_SECTOR_COUNT         16U
#define TEST_OPERATION_COUNT      60U
#define TEST_RESTART_INTERVAL     50U
#define TEST_FULL_OPERATION_COUNT 2000U

static struct comparison_config config;
static struct comparison_library library;
static struct comparison_run run;
static struct comparison_recovery recovery;

void setUp(void)
{
    const struct fsim_board *board = fsim_board_find("esp32-spi-nor");

    memset(&config, 0, sizeof(config));
    memset(&run, 0, sizeof(run));
    memset(&recovery, 0, sizeof(recovery));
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
    library.key_limit = 32U;
}

void tearDown(void)
{
    comparison_run_destroy(&run);
}

static void measure_run(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
}

static void measure_cut(uint32_t position)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_recovery(&config, &library, &run, position, &recovery));
}

static void expect_same_recovery(const struct comparison_recovery *expected,
                                 const struct comparison_recovery *actual)
{
    TEST_ASSERT_EQUAL_UINT32(expected->cut_position, actual->cut_position);
    TEST_ASSERT_EQUAL_UINT64(expected->step_index, actual->step_index);
    TEST_ASSERT_EQUAL_UINT64(expected->cut_operation_index, actual->cut_operation_index);
    TEST_ASSERT_EQUAL(expected->interrupted_status, actual->interrupted_status);
    TEST_ASSERT_EQUAL(expected->mount_status, actual->mount_status);
    TEST_ASSERT_EQUAL(expected->probed, actual->probed);
    TEST_ASSERT_EQUAL(expected->probe_status, actual->probe_status);
    TEST_ASSERT_EQUAL_UINT64(expected->recovery_work.operation_count,
                             actual->recovery_work.operation_count);
    TEST_ASSERT_EQUAL_UINT64(expected->recovery_work.simulated_time_ns,
                             actual->recovery_work.simulated_time_ns);
    TEST_ASSERT_EQUAL_UINT64(expected->recovery_work.flash.read_bytes,
                             actual->recovery_work.flash.read_bytes);
}

void test_cut_position_one_cuts_the_first_successful_put_after_its_threshold(void)
{
    size_t step_index = 0U;

    measure_run();
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_OK,
        comparison_find_cut_step(run.steps, run.step_count, TEST_OPERATION_COUNT, 1U, &step_index));
    measure_cut(1U);
    TEST_ASSERT_EQUAL_UINT32(1U, recovery.cut_position);
    TEST_ASSERT_EQUAL_UINT64(step_index, recovery.step_index);
    TEST_ASSERT_EQUAL(COMPARISON_STEP_PUT, run.steps[step_index].kind);
}

void test_cut_operation_is_the_middle_flash_operation_of_the_cut_put(void)
{
    measure_run();
    measure_cut(4U);
    TEST_ASSERT_EQUAL_UINT64(comparison_cut_operation_index(&run.steps[recovery.step_index]),
                             recovery.cut_operation_index);
}

void test_cut_leaves_the_middle_operation_of_the_put_unfinished(void)
{
    measure_run();
    measure_cut(4U);
    TEST_ASSERT_EQUAL_UINT64(((run.steps[recovery.step_index].work.operation_count + 1U) / 2U) - 1U,
                             recovery.interrupted_operation_count);
}

void test_clean_cut_fails_the_interrupted_put_with_an_io_error(void)
{
    measure_run();
    measure_cut(1U);
    TEST_ASSERT_EQUAL(KV_STATUS_IO_ERROR, recovery.interrupted_status);
}

void test_recovered_store_mounts_and_accepts_a_probe_write(void)
{
    measure_run();
    measure_cut(1U);
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK, recovery.mount_status);
    TEST_ASSERT_TRUE(recovery.probed);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, recovery.probe_status);
}

void test_repeated_cut_gives_an_identical_recovery(void)
{
    struct comparison_recovery second;

    measure_run();
    measure_cut(7U);
    second = recovery;
    measure_cut(7U);
    expect_same_recovery(&second, &recovery);
}

void test_every_cut_position_cuts_a_successful_put_of_the_full_workload(void)
{
    config.operation_count = TEST_FULL_OPERATION_COUNT;
    measure_run();
    for (uint32_t position = 1U; position <= COMPARISON_CUT_POSITION_COUNT; ++position) {
        measure_cut(position);
        TEST_ASSERT_EQUAL(COMPARISON_STEP_PUT, run.steps[recovery.step_index].kind);
        TEST_ASSERT_EQUAL(KV_STATUS_OK, run.steps[recovery.step_index].status);
    }
}

void test_invalid_cut_position_and_null_arguments_are_rejected(void)
{
    measure_run();
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_recovery(&config, &library, &run, 0U, &recovery));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_recovery(&config, &library, &run, 17U, &recovery));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_recovery(NULL, &library, &run, 1U, &recovery));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_recovery(&config, &library, &run, 1U, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cut_position_one_cuts_the_first_successful_put_after_its_threshold);
    RUN_TEST(test_cut_operation_is_the_middle_flash_operation_of_the_cut_put);
    RUN_TEST(test_cut_leaves_the_middle_operation_of_the_put_unfinished);
    RUN_TEST(test_clean_cut_fails_the_interrupted_put_with_an_io_error);
    RUN_TEST(test_recovered_store_mounts_and_accepts_a_probe_write);
    RUN_TEST(test_repeated_cut_gives_an_identical_recovery);
    RUN_TEST(test_every_cut_position_cuts_a_successful_put_of_the_full_workload);
    RUN_TEST(test_invalid_cut_position_and_null_arguments_are_rejected);
    return UNITY_END();
}
