#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_settings_kv/scan_target.h>

/* The recovery mount of the Zephyr settings store (FCB backend) after a torn erase of the flash,
 * on the 16x4096-prog1 flash with the workload of seed 0x20261018 and the preload of its erase
 * plan. The configuration has the settle switch on, one mixed byte and one erase deviation, and no
 * value change, as the deferred erase case of the explorer runs it. The cut stops flash operation
 * 16695296, which is an erase of the update.
 *
 * The recorded choice sequence has 4058 values. Its first and its last value are 1, and the other
 * 4056 are 0. Replayed, the erase leaves an element of sector 0 whose data block runs past the end
 * of the sector. fcb_flash_read refuses that block, fcb_getnext_in_sector returns with its entry
 * moved to the element, fcb_getnext_nolock returns 0 without moving the entry, and the walks of
 * settings_fcb.c loop on 0. The walk never ends, so the adapter stops it at its read budget and the
 * recovery mount reports recovery_did_not_end. */

#define CUT_OPERATION_INDEX 16695296U
#define STALL_CHOICE_COUNT  4058U

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                             .sector_count = 16U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018),
                                          .preload_before_update = true,
                                          .program_settles_unstable_bits = true,
                                          .max_mixed_bytes = 1U,
                                          .max_erase_deviations = 1U};

static uint32_t stall_choices[STALL_CHOICE_COUNT];

void setUp(void)
{
    memset(stall_choices, 0, sizeof(stall_choices));
    stall_choices[0] = 1U;
    stall_choices[STALL_CHOICE_COUNT - 1U] = 1U;
}

void tearDown(void)
{
}

static void test_unfinished_walk_stops_at_read_budget(void)
{
    const struct scan_target *target = zephyr_settings_scan_target();
    struct scan_preload_plan plan = {false, 0U};
    struct scan_deferred_result result = {NULL, NULL, false, false, 0U, 0U, 0U};
    struct choice_driver *choices = NULL;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(stall_choices, STALL_CHOICE_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_deferred_erase_case_watched(
                                              target, &config, &plan, CUT_OPERATION_INDEX, 0U,
                                              choices, NULL, NULL, &result));
    TEST_ASSERT_FALSE(choice_replay_exhausted(choices));
    TEST_ASSERT_FALSE(choice_replay_rejected(choices));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_STRING("recovery_did_not_end", result.violation_rule);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_unfinished_walk_stops_at_read_budget);
    return UNITY_END();
}
