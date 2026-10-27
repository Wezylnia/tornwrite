#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <spiffs_kv/scan_target.h>
#include <unity.h>

/* Replays of the SPIFFS cases that the lazy exploration finds with seed 0x20261018 on the
 * 16x4096-prog1 flash, each beside a sequence of the same cut that reports no violation: the
 * interrupted byte left unchanged, or every read of the unstable byte giving 0. The cases run in
 * resolution at first read with the completed units chosen: the first choice is the number of units
 * that the interrupted program completes, the next is the state of its interrupted byte at the
 * first access (0 unchanged, 1 programmed, 2 unstable), and each later choice is the value, 0 or 1,
 * of one read of the unstable bits.
 *
 * Cut 248 is the program of the whole 256-byte object index header page of a fresh slot file. It
 * writes the file's size at bytes 8 to 11 and its span-0 data page entry, 04 00, at bytes 53 and
 * 54, over the ones that the creation of the file left there.
 * - With 8 units, byte 8 is the low byte of the size. Programmed, it makes the size 0xffffff1a: the
 *   truncating open of the retried put looks up an index page of the file that does not exist, and
 *   the retried put fails. Unchanged, it leaves the size 0xffffffff, which SPIFFS takes as an empty
 *   file, and the retried put commits.
 * - With 54 units, byte 54 is the high byte of the entry. A read of 0 gives the entry 0x0004, the
 *   page of the new record; a read of 1 gives 0xff04, which SPIFFS rejects, so the slot reads as
 *   invalid. The first instance reads the byte three times; the second mount reads it once more.
 *
 * Cut 5854, with the preload and the retry, is the program of the two-byte magic 26 04 of block 1
 * at 0x010fc after the block's erase. With 1 unit, the second byte is unstable. While it reads 0x04
 * the magic is valid, and the retried put writes into the block. When the second mount reads 0xff,
 * the magic is wrong, the mount erases the block, and the retried value is lost. The first instance
 * reads the byte 13 times; when every read gives 0, the run reads it 36 times. */

#define FRESH_HEADER_CUT 248U
#define BLOCK_MAGIC_CUT  5854U

static const struct scan_config update_config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                                    .sector_count = 16U,
                                                                    .read_unit_bytes = 1U,
                                                                    .program_unit_bytes = 1U},
                                                 .workload_seed = UINT64_C(0x20261018),
                                                 .choose_completed_units = true};
static const struct scan_config retry_config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                                   .sector_count = 16U,
                                                                   .read_unit_bytes = 1U,
                                                                   .program_unit_bytes = 1U},
                                                .workload_seed = UINT64_C(0x20261018),
                                                .retry_interrupted_update = true,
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

/* Runs the deferred case of `config` at `cut_operation_index`, with at most `max_value_changes`
 * value changes, on the replayed `choices`, and returns its outcome. */
static struct scan_deferred_result replay(const struct scan_config *config,
                                          uint64_t cut_operation_index, uint32_t max_value_changes,
                                          const uint32_t *choices, size_t choice_count)
{
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, choice_count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(spiffs_scan_target(), config, cut_operation_index,
                                                 max_value_changes, driver, NULL, &result));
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

static void test_programmed_size_byte_of_a_torn_fresh_header_fails_the_retried_put(void)
{
    static const uint32_t choices[] = {8U, 1U};
    const struct scan_deferred_result result =
        replay(&retry_config, FRESH_HEADER_CUT, 0U, choices, 2U);
    expect_outcome(&result, "recovery_not_writable",
                   "the interrupted update could not be put again after recovery", 8U);
}

static void test_unchanged_size_byte_of_a_torn_fresh_header_lets_the_retried_put_commit(void)
{
    static const uint32_t choices[] = {8U, 0U};
    const struct scan_deferred_result result =
        replay(&retry_config, FRESH_HEADER_CUT, 0U, choices, 2U);
    expect_outcome(&result, NULL, "retried update committed; state matches the new state", 8U);
}

static void test_span_zero_entry_read_differently_by_two_mounts_diverges(void)
{
    static const uint32_t choices[] = {54U, 2U, 0U, 0U, 0U, 1U};
    const struct scan_deferred_result result =
        replay(&update_config, FRESH_HEADER_CUT, 1U, choices, 6U);
    expect_outcome(&result, "mount_divergence", "second cold mount differs from the first", 54U);
}

static void test_span_zero_entry_read_as_programmed_by_both_mounts_passes(void)
{
    static const uint32_t choices[] = {54U, 2U, 0U, 0U, 0U, 0U};
    const struct scan_deferred_result result =
        replay(&update_config, FRESH_HEADER_CUT, 1U, choices, 6U);
    expect_outcome(&result, NULL, "recovered state matches a complete update state", 54U);
}

static void test_block_magic_read_differently_by_two_mounts_diverges(void)
{
    static const uint32_t choices[] = {1U, 2U, 0U, 0U, 0U, 0U, 0U, 0U,
                                       0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U};
    const struct scan_deferred_result result =
        replay(&preload_retry_config, BLOCK_MAGIC_CUT, 1U, choices, 16U);
    expect_outcome(&result, "mount_divergence", "second cold mount differs from the first", 1U);
}

static void test_block_magic_read_as_programmed_by_every_read_passes(void)
{
    static const uint32_t choices[38] = {1U, 2U};
    const struct scan_deferred_result result =
        replay(&preload_retry_config, BLOCK_MAGIC_CUT, 1U, choices, 38U);
    expect_outcome(&result, NULL, "retried update committed; state matches the new state", 1U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_programmed_size_byte_of_a_torn_fresh_header_fails_the_retried_put);
    RUN_TEST(test_unchanged_size_byte_of_a_torn_fresh_header_lets_the_retried_put_commit);
    RUN_TEST(test_span_zero_entry_read_differently_by_two_mounts_diverges);
    RUN_TEST(test_span_zero_entry_read_as_programmed_by_both_mounts_passes);
    RUN_TEST(test_block_magic_read_differently_by_two_mounts_diverges);
    RUN_TEST(test_block_magic_read_as_programmed_by_every_read_passes);
    return UNITY_END();
}
