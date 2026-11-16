#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_settings_kv/scan_target.h>

/* One torn program of the Zephyr settings store (FCB backend), replayed on the 16x4096-prog1 flash
 * with the workload of seed 0x20261018 and no preload. The run settles the unstable bits that a
 * completed program clears, bounds the mixed bytes at 1, and bounds the erase deviations at 1; the
 * value-change bound is 0. The cut is at flash operation 51. The explorer enumerates 34 runs of
 * this cut: 15 of them violate, all with recovery_mount_failed, at the choice sequences 3,0 to
 * 3,14.
 *
 * The replayed case leaves a partly programmed element at the write frontier. Its length runs past
 * the end of its sector, so the walk of fcb_init reads past the sector end and stops with an I/O
 * error, and the library does not mount. */

#define CUT_OPERATION_INDEX  51U
#define MOUNT_FAILED_RULE    "recovery_mount_failed"
#define MOUNT_FAILED_DETAILS "library did not mount after interruption"

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                             .sector_count = 16U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018),
                                          .program_settles_unstable_bits = true,
                                          .max_mixed_bytes = 1U,
                                          .max_erase_deviations = 1U};

static const uint32_t shortest_choices[] = {3U, 0U};
static const uint32_t last_violating_choices[] = {3U, 14U};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Runs the deferred case at the cut on the replayed choices, with no value change, and returns its
 * outcome. The choices are the `count` values of `choices`. */
static struct scan_deferred_result replay(const uint32_t *choices, size_t count)
{
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(zephyr_settings_scan_target(), &config,
                                                 CUT_OPERATION_INDEX, 0U, driver, NULL, &result));
    choice_driver_destroy(driver);
    return result;
}

static void test_shortest_torn_length_choices_report_mount_failure(void)
{
    const struct scan_deferred_result result =
        replay(shortest_choices, sizeof(shortest_choices) / sizeof(shortest_choices[0]));

    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_DETAILS, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

static void test_last_violating_torn_length_choices_report_mount_failure(void)
{
    const struct scan_deferred_result result = replay(
        last_violating_choices, sizeof(last_violating_choices) / sizeof(last_violating_choices[0]));

    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_DETAILS, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_shortest_torn_length_choices_report_mount_failure);
    RUN_TEST(test_last_violating_torn_length_choices_report_mount_failure);
    return UNITY_END();
}
