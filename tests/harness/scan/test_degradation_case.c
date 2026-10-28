/* Statuses that no test returns: NO_MEMORY, from the host allocations of the bound-table driver and
 * of the run; and DEVICE_ERROR, which the run returns when the simulator fails on a device that it
 * created itself. */

#include <stdbool.h>
#include <stdint.h>

#include <littlefs_kv/scan_target.h>
#include <scan/degradation_case.h>
#include <scan/scan.h>
#include <unity.h>

/* The degradation runs of littlefs on 8 sectors of 256 bytes, read and programmed 16 bytes at a
 * time, with the workload seed 0x20261018. The trace of its uninterrupted update holds the
 * operations 30 to 217 of the flash, and three of them are programs:
 * - operation 33, 32 bytes at address 480 of sector 1, which the seeded driver of the cut tears
 *   after 1 unit. The interrupted unit, bytes 496 to 511, is programmed with 30 20 00 00 09 70 1f
 *   f4 07 2b 9f d8 d0 ff ff ff over erased bytes, so its 13 bytes that are not 0xFF hold deferred
 *   bits;
 * - operation 193, 144 bytes at address 0, torn after 4 units. The interrupted unit, bytes 64 to
 *   79, holds 31 18 10 26 20 01 00 00 00 e6 ef d9 df 20 00 0c: 16 bytes with deferred bits;
 * - operation 216, 80 bytes at address 144, torn after 0 units. The interrupted unit, bytes 144 to
 *   159, holds 1f ff f8 12 0f e0 00 00 40 00 00 09 6b 31 38 31: 15 bytes with deferred bits.
 * The run makes every deferred byte unstable, and its first reads draw every one of them, so the
 * settled count of a run is the number of those bytes. The flash operations after the checkpoint
 * are the operations of the second cold mount and of the write probe, which the operation watch
 * reports for the third library instance as reads, programs and erases. Operation 105 is the
 * update's one erase, of sector 0. */

static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_preload_plan no_preload_plan = {true, 0U};

#define FIRST_PROGRAM  33U
#define SECOND_PROGRAM 193U
#define THIRD_PROGRAM  216U
#define ERASE          105U

#define PASS_DETAILS "recovered state matches a complete update state"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Runs the degradation case of littlefs with the preload plan of no preload. */
static enum scan_status run_littlefs(uint64_t cut_operation_index, uint32_t read_value,
                                     struct scan_deferred_result *result)
{
    return scan_run_degradation_case(littlefs_scan_target(), &littlefs_config, &no_preload_plan,
                                     cut_operation_index, read_value, result);
}

/* Checks every field of a run that has settled its bytes and ended at its oracle. */
static void expect_result(const struct scan_deferred_result *result, const char *rule,
                          const char *details, uint64_t completed_units,
                          uint64_t operations_after_checkpoint, uint64_t settled_byte_count)
{
    TEST_ASSERT_EQUAL_STRING(rule, result->violation_rule);
    TEST_ASSERT_EQUAL_STRING(details, result->details);
    TEST_ASSERT_FALSE(result->stopped);
    TEST_ASSERT_FALSE(result->choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(completed_units, result->completed_unit_count);
    TEST_ASSERT_EQUAL_UINT64(operations_after_checkpoint, result->operations_after_checkpoint);
    TEST_ASSERT_EQUAL_UINT64(settled_byte_count, result->settled_byte_count);
}

/* Checks that a refused run left a result that holds no violation, no flag and no count. */
static void expect_cleared(const struct scan_deferred_result *result)
{
    TEST_ASSERT_NULL(result->violation_rule);
    TEST_ASSERT_NULL(result->details);
    TEST_ASSERT_FALSE(result->stopped);
    TEST_ASSERT_FALSE(result->choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(0U, result->completed_unit_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->operations_after_checkpoint);
    TEST_ASSERT_EQUAL_UINT64(0U, result->settled_byte_count);
}

/* A result that every field of a refused run must overwrite. */
#define FILLED_RESULT {"rule", "details", true, true, 77U, 88U, 99U}

/* The first program: 13 settled bytes. After 1 unit, the read value 0 leaves the bits of those
 * bytes set (erased) and the read value 1 leaves them cleared (programmed). The first state check
 * and the second cold mount recover the same state, so neither run violates a rule; the 31
 * operations after the checkpoint are 25 reads, 4 programs and 2 erases. */
static void test_first_program_read_as_zero_settles_thirteen_bytes_and_passes(void)
{
    struct scan_deferred_result result = FILLED_RESULT;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, run_littlefs(FIRST_PROGRAM, 0U, &result));
    expect_result(&result, NULL, PASS_DETAILS, 1U, 31U, 13U);
}

static void test_first_program_read_as_one_settles_thirteen_bytes_and_passes(void)
{
    struct scan_deferred_result result = FILLED_RESULT;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, run_littlefs(FIRST_PROGRAM, 1U, &result));
    expect_result(&result, NULL, PASS_DETAILS, 1U, 31U, 13U);
}

/* The second program: 4 completed units and 16 settled bytes, in both runs; the 34 operations after
 * the checkpoint are 28 reads, 4 programs and 2 erases. */
static void test_second_program_read_either_way_completes_four_units_and_settles_sixteen(void)
{
    struct scan_deferred_result read_zero = FILLED_RESULT;
    struct scan_deferred_result read_one = FILLED_RESULT;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, run_littlefs(SECOND_PROGRAM, 0U, &read_zero));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, run_littlefs(SECOND_PROGRAM, 1U, &read_one));
    expect_result(&read_zero, NULL, PASS_DETAILS, 4U, 34U, 16U);
    expect_result(&read_one, NULL, PASS_DETAILS, 4U, 34U, 16U);
}

/* The third program completes no unit and settles 15 bytes. The runs differ in the bytes that the
 * second cold mount finds in the interrupted unit: erased with the read value 0, programmed with 1.
 * Neither violates a rule, and the library does 326 operations after the checkpoint with the read
 * value 0 (319 reads, 5 programs, 2 erases) and 165 with 1 (157 reads, 5 programs, 3 erases). */
static void test_third_program_read_as_zero_takes_326_operations_after_the_checkpoint(void)
{
    struct scan_deferred_result result = FILLED_RESULT;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, run_littlefs(THIRD_PROGRAM, 0U, &result));
    expect_result(&result, NULL, PASS_DETAILS, 0U, 326U, 15U);
}

static void test_third_program_read_as_one_takes_165_operations_after_the_checkpoint(void)
{
    struct scan_deferred_result result = FILLED_RESULT;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, run_littlefs(THIRD_PROGRAM, 1U, &result));
    expect_result(&result, NULL, PASS_DETAILS, 0U, 165U, 15U);
}

static void test_a_run_repeats_its_outcome_exactly(void)
{
    struct scan_deferred_result first = FILLED_RESULT;
    struct scan_deferred_result second = FILLED_RESULT;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, run_littlefs(THIRD_PROGRAM, 0U, &first));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, run_littlefs(THIRD_PROGRAM, 0U, &second));
    expect_result(&first, NULL, PASS_DETAILS, 0U, 326U, 15U);
    expect_result(&second, NULL, PASS_DETAILS, 0U, 326U, 15U);
}

/* The read values are 0 and 1; 2 is the first value past them, and UINT32_MAX the largest. */
static void test_run_refuses_a_read_value_past_one_and_clears_the_result(void)
{
    struct scan_deferred_result result = FILLED_RESULT;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, run_littlefs(FIRST_PROGRAM, 2U, &result));
    expect_cleared(&result);
    result = (struct scan_deferred_result)FILLED_RESULT;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          run_littlefs(FIRST_PROGRAM, UINT32_MAX, &result));
    expect_cleared(&result);
}

/* A configuration that chooses the completed units would have the run answer that choice with its
 * table, so the run refuses it. */
static void test_run_refuses_a_configuration_that_chooses_the_completed_units(void)
{
    struct scan_config chosen = littlefs_config;
    struct scan_deferred_result result = FILLED_RESULT;

    chosen.choose_completed_units = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_degradation_case(littlefs_scan_target(), &chosen,
                                                    &no_preload_plan, FIRST_PROGRAM, 0U, &result));
    expect_cleared(&result);
}

/* The erase at operation 105, operation 1 before the update, operation 218 after it, and the
 * index 0 are not program operations of the update. */
static void test_run_refuses_an_index_that_is_not_a_program_operation(void)
{
    static const uint64_t indices[4] = {ERASE, 1U, 218U, 0U};

    for (size_t index = 0U; index < 4U; ++index) {
        struct scan_deferred_result result = FILLED_RESULT;

        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                              run_littlefs(indices[index], 0U, &result));
        expect_cleared(&result);
    }
}

static void test_run_refuses_a_plan_that_is_not_reached(void)
{
    static const struct scan_preload_plan not_reached = {false, 0U};
    struct scan_deferred_result result = FILLED_RESULT;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_degradation_case(littlefs_scan_target(), &littlefs_config,
                                                    &not_reached, FIRST_PROGRAM, 0U, &result));
    expect_cleared(&result);
}

static void test_run_refuses_null_arguments(void)
{
    struct scan_deferred_result result = FILLED_RESULT;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_degradation_case(littlefs_scan_target(), &littlefs_config,
                                                    &no_preload_plan, FIRST_PROGRAM, 0U, NULL));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_degradation_case(NULL, &littlefs_config, &no_preload_plan,
                                                    FIRST_PROGRAM, 0U, &result));
    expect_cleared(&result);
    result = (struct scan_deferred_result)FILLED_RESULT;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_degradation_case(littlefs_scan_target(), NULL, &no_preload_plan,
                                                    FIRST_PROGRAM, 0U, &result));
    expect_cleared(&result);
    result = (struct scan_deferred_result)FILLED_RESULT;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_degradation_case(littlefs_scan_target(), &littlefs_config, NULL,
                                                    FIRST_PROGRAM, 0U, &result));
    expect_cleared(&result);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_first_program_read_as_zero_settles_thirteen_bytes_and_passes);
    RUN_TEST(test_first_program_read_as_one_settles_thirteen_bytes_and_passes);
    RUN_TEST(test_second_program_read_either_way_completes_four_units_and_settles_sixteen);
    RUN_TEST(test_third_program_read_as_zero_takes_326_operations_after_the_checkpoint);
    RUN_TEST(test_third_program_read_as_one_takes_165_operations_after_the_checkpoint);
    RUN_TEST(test_a_run_repeats_its_outcome_exactly);
    RUN_TEST(test_run_refuses_a_read_value_past_one_and_clears_the_result);
    RUN_TEST(test_run_refuses_a_configuration_that_chooses_the_completed_units);
    RUN_TEST(test_run_refuses_an_index_that_is_not_a_program_operation);
    RUN_TEST(test_run_refuses_a_plan_that_is_not_reached);
    RUN_TEST(test_run_refuses_null_arguments);
    return UNITY_END();
}
