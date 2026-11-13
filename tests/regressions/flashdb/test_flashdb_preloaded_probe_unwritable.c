#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashdb_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* One torn program of the FlashDB store, replayed on the 16x4096-prog1 flash with the preloaded
 * workload of seed 0x20261018: the filler puts come before the update, and the completed units of
 * the interrupted program are drawn from the case's own choices. The cut is at flash operation
 * 795865, and one value change of an unstable byte is allowed. The 21 choices are 0 and 2, then 18
 * zeros, then 1.
 *
 * The sector header that the moved records use reads as empty after the moves, so the recovery's
 * write probe cannot write, read back and remove its key, and the run reports
 * recovery_not_writable. */

#define CUT_OPERATION_INDEX  795865U
#define MAX_VALUE_CHANGES    1U
#define PROBE_FAILED_RULE    "recovery_not_writable"
#define PROBE_FAILED_DETAILS "store could not write, read back and remove the probe key"

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                             .sector_count = 16U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018),
                                          .preload_before_update = true,
                                          .choose_completed_units = true};

static const uint32_t choices[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                   0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U};

_Static_assert(sizeof(choices) / sizeof(choices[0]) == 21U, "the recorded case has 21 choices");

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_torn_program_at_795865_leaves_the_probe_unwritable_after_moved_records(void)
{
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(choices, sizeof(choices) / sizeof(choices[0]), &driver));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_run_deferred_case(flashdb_scan_target(), &config, CUT_OPERATION_INDEX,
                                               MAX_VALUE_CHANGES, driver, NULL, &result));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_DETAILS, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_torn_program_at_795865_leaves_the_probe_unwritable_after_moved_records);
    return UNITY_END();
}
