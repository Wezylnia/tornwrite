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
 * 798859, and no value change of an unstable byte is allowed. The 3 choices are 2, 2 and 1.
 *
 * A header byte of the programmed sector reads as erased after the cut, so the recovered state is
 * neither a complete update state, and the run reports cut_partial_value. */

#define CUT_OPERATION_INDEX   798859U
#define MAX_VALUE_CHANGES     0U
#define PARTIAL_VALUE_RULE    "cut_partial_value"
#define PARTIAL_VALUE_DETAILS "recovered state is neither complete update state"

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                             .sector_count = 16U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018),
                                          .preload_before_update = true,
                                          .choose_completed_units = true};

static const uint32_t choices[] = {2U, 2U, 1U};

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_torn_program_at_798859_leaves_a_partial_header_byte_after_the_cut(void)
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
    TEST_ASSERT_EQUAL_STRING(PARTIAL_VALUE_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(PARTIAL_VALUE_DETAILS, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_torn_program_at_798859_leaves_a_partial_header_byte_after_the_cut);
    return UNITY_END();
}
