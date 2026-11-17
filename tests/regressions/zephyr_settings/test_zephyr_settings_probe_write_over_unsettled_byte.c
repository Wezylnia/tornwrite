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
 * with the workload of seed 0x20261018 and no preload. The run has no switch: a completed program
 * does not settle the unstable bits it reaches, the mixed bytes are not bounded, and the erase
 * deviations are not bounded; the value-change bound is 0. The cut is at flash operation 52. The
 * explorer enumerates 4 runs of this cut, and the one violating run is run 4, with the choice
 * sequence 2,1.
 *
 * The replayed case leaves an unstable byte at the write frontier. The library reads that byte as
 * erased when it mounts, and writes the probe key's element into it. The probe's element then does
 * not read back, so the probe fails. */

#define CUT_OPERATION_INDEX  52U
#define PROBE_FAILED_RULE    "recovery_not_writable"
#define PROBE_FAILED_DETAILS "store could not write, read back and remove the probe key"

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                             .sector_count = 16U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018)};

static const uint32_t choices[] = {2U, 1U};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Runs the deferred case at the cut on the replayed choices, with no value change, and returns its
 * outcome. */
static struct scan_deferred_result replay(void)
{
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(choices, sizeof(choices) / sizeof(choices[0]), &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(zephyr_settings_scan_target(), &config,
                                                 CUT_OPERATION_INDEX, 0U, driver, NULL, &result));
    choice_driver_destroy(driver);
    return result;
}

static void test_probe_key_does_not_read_back_after_write_over_unstable_byte(void)
{
    const struct scan_deferred_result result = replay();

    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_DETAILS, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_probe_key_does_not_read_back_after_write_over_unstable_byte);
    return UNITY_END();
}
