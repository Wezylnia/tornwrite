#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <esp_idf_nvs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* Replays of the ESP-IDF NVS cases that the lazy exploration finds with seed 0x20261018 and the
 * preload on the 16x4096-prog1 flash, each beside the sequence that differs from it in its last
 * choice and reports no violation. The cases run in resolution at first access with the completed
 * units chosen: the first choice is the number of units that the interrupted program completes, the
 * next is the state of its interrupted byte at the first access (2 unstable), and each later choice
 * is the value, 0 or 1, of one read of the unstable bits. In each case the first instance reads the
 * byte once and the second mount reads it once.
 *
 * Cut 9651 is the program of the 4-byte entry state word of page 15 at 0x0f020, which moves entry 0
 * from EMPTY (11) to WRITTEN (10). With 0 units, bit 0 of byte 0 is unstable. A read of 0 gives
 * 0xfe, so the entry is written, and the first instance reads the new value. A read of 1 gives
 * 0xff, so the entry is empty with a header that is not erased: the second mount marks it erased,
 * and the key is absent.
 *
 * Cut 9649, with the retry, is the program of the 32-byte header of page 15 at 0x0f000. With 31
 * units, byte 31, the high byte 0x5a of the header CRC, keeps the four unstable bits 0xa5. A read
 * of 0 gives 0x5a: the CRC matches, and the retried put writes into the page. A read of 1 gives
 * 0xff: the CRC does not match, the second mount takes the page as corrupt, and the key is absent.
 */

#define ENTRY_STATE_CUT 9651U
#define PAGE_HEADER_CUT 9649U

static const struct scan_config preload_config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                                     .sector_count = 16U,
                                                                     .read_unit_bytes = 1U,
                                                                     .program_unit_bytes = 1U},
                                                  .workload_seed = UINT64_C(0x20261018),
                                                  .preload_before_update = true,
                                                  .choose_completed_units = true};
static const struct scan_config preload_retry_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .retry_interrupted_update = true,
    .preload_before_update = true,
    .choose_completed_units = true};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Runs the deferred case of `config` at `cut_operation_index`, with at most one value change, on
 * the replayed `choices`, and returns its outcome. */
static struct scan_deferred_result replay(const struct scan_config *config,
                                          uint64_t cut_operation_index, const uint32_t *choices,
                                          size_t choice_count)
{
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, choice_count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(esp_idf_nvs_scan_target(), config,
                                                 cut_operation_index, 1U, driver, NULL, &result));
    choice_driver_destroy(driver);
    return result;
}

/* Checks every field of a run that ends at its oracle without a checkpoint. `rule` is NULL for a
 * run that reports no violation. */
static void expect_outcome(const struct scan_deferred_result *result, const char *rule,
                           const char *details, uint64_t completed_units)
{
    TEST_ASSERT_EQUAL_STRING(rule, result->violation_rule);
    TEST_ASSERT_EQUAL_STRING(details, result->details);
    TEST_ASSERT_FALSE(result->stopped);
    TEST_ASSERT_FALSE(result->choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(completed_units, result->completed_unit_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->operations_after_checkpoint);
}

static void test_entry_state_read_differently_by_two_mounts_diverges(void)
{
    static const uint32_t choices[] = {0U, 2U, 0U, 1U};
    const struct scan_deferred_result result =
        replay(&preload_config, ENTRY_STATE_CUT, choices, 4U);
    expect_outcome(&result, "mount_divergence", "second cold mount differs from the first", 0U);
}

static void test_entry_state_read_as_written_by_both_mounts_passes(void)
{
    static const uint32_t choices[] = {0U, 2U, 0U, 0U};
    const struct scan_deferred_result result =
        replay(&preload_config, ENTRY_STATE_CUT, choices, 4U);
    expect_outcome(&result, NULL, "recovered state matches a complete update state", 0U);
}

static void test_page_header_crc_read_differently_by_two_mounts_diverges(void)
{
    static const uint32_t choices[] = {31U, 2U, 0U, 1U};
    const struct scan_deferred_result result =
        replay(&preload_retry_config, PAGE_HEADER_CUT, choices, 4U);
    expect_outcome(&result, "mount_divergence", "second cold mount differs from the first", 31U);
}

static void test_page_header_crc_read_as_written_by_both_mounts_passes(void)
{
    static const uint32_t choices[] = {31U, 2U, 0U, 0U};
    const struct scan_deferred_result result =
        replay(&preload_retry_config, PAGE_HEADER_CUT, choices, 4U);
    expect_outcome(&result, NULL, "retried update committed; state matches the new state", 31U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_entry_state_read_differently_by_two_mounts_diverges);
    RUN_TEST(test_entry_state_read_as_written_by_both_mounts_passes);
    RUN_TEST(test_page_header_crc_read_differently_by_two_mounts_diverges);
    RUN_TEST(test_page_header_crc_read_as_written_by_both_mounts_passes);
    return UNITY_END();
}
