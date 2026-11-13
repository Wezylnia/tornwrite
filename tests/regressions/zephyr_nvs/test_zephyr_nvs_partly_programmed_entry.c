#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>

/* One torn program of the Zephyr NVS store, replayed on the 16x4096-prog1 flash with the workload
 * of seed 0x20261018 and no preload. The cut is at flash operation 810, and the case has 23
 * choices: 2, then 21 zeros, then 1. The run uses the generic NOR profile, which does not settle
 * the unstable bits that a program reaches, so a program over an unstable bit leaves the bit
 * unstable. This is the unsettled-program model: the unstable bits of an interrupted program stay
 * unstable until a complete erase settles them.
 *
 * With one value change, the write probe of the recovery cannot write its key, and the run reports
 * recovery_not_writable. With no value change, the same choices report no violation: the recovered
 * state matches a complete update state. */

#define CUT_OPERATION_INDEX  810U
#define PROBE_FAILED_RULE    "recovery_not_writable"
#define PROBE_FAILED_DETAILS "store could not write, read back and remove the probe key"
#define RECOVERED_DETAILS    "recovered state matches a complete update state"

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                             .sector_count = 16U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018)};

static const uint32_t choices[] = {2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                   0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Runs the deferred case at the cut with the bound of `max_value_changes` on the replayed choices,
 * and returns its outcome. */
static struct scan_deferred_result replay(uint32_t max_value_changes)
{
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(choices, sizeof(choices) / sizeof(choices[0]), &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(zephyr_nvs_scan_target(), &config,
                                                 CUT_OPERATION_INDEX, max_value_changes, driver,
                                                 NULL, &result));
    choice_driver_destroy(driver);
    return result;
}

static void test_write_probe_fails_after_a_partly_programmed_entry_with_one_value_change(void)
{
    const struct scan_deferred_result result = replay(1U);

    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_DETAILS, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

static void test_same_choices_with_no_value_change_report_a_recovered_state(void)
{
    const struct scan_deferred_result result = replay(0U);

    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(RECOVERED_DETAILS, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_write_probe_fails_after_a_partly_programmed_entry_with_one_value_change);
    RUN_TEST(test_same_choices_with_no_value_change_report_a_recovered_state);
    return UNITY_END();
}
