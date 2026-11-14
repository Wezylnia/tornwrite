/* The oracle rules that degradation runs report, on libraries whose runs violate them. Each library
 * runs on 16 sectors of 4096 bytes, read and programmed one byte at a time, with the workload seed
 * 0x20261018 unless a test names another, so the interrupted unit of a torn program is one byte.
 * The operations after the checkpoint are those that the operation watch of the deferred run
 * reports for the third library instance: the second cold mount and the write probe.
 *
 * A run without the settling uses the driver of the degradation case, entry 2 for the bound 3 and
 * the read value for the bound 2, with a checkpoint that does not settle; it is the same run with
 * the settling left out.
 *
 * The rule that no degradation run of the seven libraries on this geometry violates, with the seeds
 * 0x20261018 to 0x20261020 and each workload: ghost_value, which the write probe checks beside
 * recovery_not_writable. Statuses that no test returns are those of
 * test_degradation_case.c: NO_MEMORY and DEVICE_ERROR. */

#include <stdbool.h>
#include <stdint.h>

#include <choice/choice.h>
#include <esp_idf_nvs_kv/scan_target.h>
#include <flashdb_kv/scan_target.h>
#include <scan/degradation_case.h>
#include <scan/scan.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zms_kv/scan_target.h>

static const struct scan_config byte_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_preload_plan no_preload_plan = {true, 0U};

#define PASS_DETAILS          "recovered state matches a complete update state"
#define DIVERGENCE_DETAILS    "second cold mount differs from the first"
#define NOT_WRITABLE_DETAILS  "store could not write, read back and remove the probe key"
#define RETRY_MISSING_DETAILS "retried update does not hold the new value"
#define PARTIAL_DETAILS       "recovered state is neither complete update state"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Checks every field of a run that ended at its oracle. */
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

static bool continue_after_checkpoint(void *context, uint64_t flash_digest,
                                      uint64_t first_values_digest, const uint8_t *value,
                                      size_t value_length, bool present)
{
    (void)context;
    (void)flash_digest;
    (void)first_values_digest;
    (void)value;
    (void)value_length;
    (void)present;
    return true;
}

/* Runs the degradation case of `cut` with `read_value` and without the settling. */
static struct scan_deferred_result run_without_settling(const struct scan_target *target,
                                                        uint64_t cut, uint32_t read_value)
{
    const uint32_t table[3] = {0U, read_value, 2U};
    const struct scan_checkpoint checkpoint = {.continue_case = continue_after_checkpoint,
                                               .settle_read_unstable_bytes = false};
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_by_bound(table, 3U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case_planned(target, &byte_config, &no_preload_plan,
                                                         cut, 0U, choices, &checkpoint, &result));
    choice_driver_destroy(choices);
    return result;
}

/* FlashDB cut 163 completes no unit, and its interrupted byte is read before the checkpoint. With
 * the read value 0 the settling sets its unstable bits, and the second cold mount recovers a state
 * other than the first one: the run ends at the divergence after 188 operations, 187 reads and 1
 * program of the third instance, before the write probe. */
static void test_flashdb_cut_163_read_as_zero_diverges_at_the_second_cold_mount(void)
{
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_degradation_case(flashdb_scan_target(), &byte_config,
                                                    &no_preload_plan, 163U, 0U, &result));
    expect_result(&result, "mount_divergence", DIVERGENCE_DETAILS, 0U, 188U, 1U);
}

/* The same run without the settling passes: the second cold mount reads the byte as the first one
 * did, and the mount and the write probe make 658 operations, 652 reads and 6 programs. The
 * divergence above comes from the settling. */
static void test_flashdb_cut_163_read_as_zero_without_the_settling_passes(void)
{
    const struct scan_deferred_result result =
        run_without_settling(flashdb_scan_target(), 163U, 0U);

    expect_result(&result, NULL, PASS_DETAILS, 0U, 658U, 0U);
}

/* With the read value 1 the settling clears the unstable bits, and the second cold mount recovers
 * the first state: the run passes after 666 operations, 660 reads and 6 programs. */
static void test_flashdb_cut_163_read_as_one_passes(void)
{
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_degradation_case(flashdb_scan_target(), &byte_config,
                                                    &no_preload_plan, 163U, 1U, &result));
    expect_result(&result, NULL, PASS_DETAILS, 0U, 666U, 1U);
}

/* ZMS cut 443 completes 13 units and settles its one read byte. The second cold mount agrees with
 * the first, and the write probe cannot write, read back and remove its key: 313 operations, 310
 * reads and 3 programs. The run without the settling gives the same outcome, so the probe fails
 * whatever the settled byte holds. */
static void test_zms_cut_443_fails_the_write_probe_with_and_without_the_settling(void)
{
    struct scan_deferred_result settled = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_degradation_case(zms_scan_target(), &byte_config,
                                                    &no_preload_plan, 443U, 0U, &settled));
    const struct scan_deferred_result unsettled = run_without_settling(zms_scan_target(), 443U, 0U);

    expect_result(&settled, "recovery_not_writable", NOT_WRITABLE_DETAILS, 13U, 313U, 1U);
    expect_result(&unsettled, "recovery_not_writable", NOT_WRITABLE_DETAILS, 13U, 313U, 0U);
}

/* Zephyr NVS cut 810 with the retry completes 9 units. The retried update's committed state comes
 * before the checkpoint and does not hold the new value, so the run ends there: it settles no byte
 * and makes no operation after the checkpoint. */
static void test_zephyr_nvs_cut_810_with_the_retry_fails_its_retry_check_before_the_checkpoint(void)
{
    struct scan_config retry = byte_config;
    struct scan_deferred_result result = {0};

    retry.retry_interrupted_update = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_degradation_case(zephyr_nvs_scan_target(), &retry,
                                                    &no_preload_plan, 810U, 1U, &result));
    expect_result(&result, "confirmed_write_missing", RETRY_MISSING_DETAILS, 9U, 0U, 0U);
}

/* ESP-IDF NVS with the seed 0x20261019: cut 176 completes 2 units, and with either read value the
 * first instance recovers a state that is neither complete update state. The run ends at its
 * first check, so it settles no byte and makes no operation after the checkpoint. */
static void test_esp_idf_nvs_cut_176_fails_cut_atomicity_with_either_read_value(void)
{
    struct scan_config seed_config = byte_config;
    struct scan_deferred_result read_zero = {0};
    struct scan_deferred_result read_one = {0};

    seed_config.workload_seed = UINT64_C(0x20261019);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_degradation_case(esp_idf_nvs_scan_target(), &seed_config,
                                                    &no_preload_plan, 176U, 0U, &read_zero));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_degradation_case(esp_idf_nvs_scan_target(), &seed_config,
                                                    &no_preload_plan, 176U, 1U, &read_one));
    expect_result(&read_zero, "cut_partial_value", PARTIAL_DETAILS, 2U, 0U, 0U);
    expect_result(&read_one, "cut_partial_value", PARTIAL_DETAILS, 2U, 0U, 0U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_esp_idf_nvs_cut_176_fails_cut_atomicity_with_either_read_value);
    RUN_TEST(test_flashdb_cut_163_read_as_zero_diverges_at_the_second_cold_mount);
    RUN_TEST(test_flashdb_cut_163_read_as_zero_without_the_settling_passes);
    RUN_TEST(test_flashdb_cut_163_read_as_one_passes);
    RUN_TEST(test_zms_cut_443_fails_the_write_probe_with_and_without_the_settling);
    RUN_TEST(test_zephyr_nvs_cut_810_with_the_retry_fails_its_retry_check_before_the_checkpoint);
    return UNITY_END();
}
