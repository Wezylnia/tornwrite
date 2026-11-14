/* Statuses that no test returns: NO_MEMORY, from the host allocations of the run; and DEVICE_ERROR,
 * which the run returns when the simulator fails on a device that it created itself, and which the
 * settling would return only for a NULL device, that the run never passes. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashdb_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <unity.h>

/* The settling of the checkpoint of a deferred run. LittleFS runs on 8 sectors of 256 bytes, read
 * and programmed 16 bytes at a time, with the workload seed 0x20261018. The cut is the update's
 * first program, operation 33, 32 bytes at address 480; its seeded driver completes 1 unit, so the
 * second unit holds deferred bits in bytes 496 to 508, the bytes whose programmed value is not
 * 0xFF. The first read of the sector, operation 36 by the mount of the first instance after the
 * cut, draws the state of each of those 13 bytes, in increasing address order. The choices 2 and
 * then zeros make byte 496 unstable and leave the other 12 unchanged, and each read of byte 496
 * draws the value 0. */

static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

#define LITTLEFS_CUT_OPERATION 33U

void setUp(void)
{
}

void tearDown(void)
{
}

/* Records the calls that a deferred run makes to its checkpoint. */
struct checkpoint_record {
    uint32_t calls;
    bool stop;
    uint64_t digest;
};

static bool record_checkpoint(void *context, uint64_t flash_digest, uint64_t first_values_digest,
                              const uint8_t *value, size_t value_length, bool present)
{
    struct checkpoint_record *record = context;

    (void)first_values_digest;
    (void)value;
    (void)value_length;
    (void)present;
    ++record->calls;
    record->digest = flash_digest;
    return !record->stop;
}

/* Runs the littlefs cut with one value change allowed, the prefix of `choices` and then zeros, and
 * a checkpoint that settles or not. */
static struct scan_deferred_result run_littlefs_cut(const uint32_t *choices, size_t choice_count,
                                                    bool settle, struct checkpoint_record *record)
{
    const struct scan_checkpoint checkpoint = {.continue_case = record_checkpoint,
                                               .context = record,
                                               .settle_read_unstable_bytes = settle};
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(choices, choice_count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(littlefs_scan_target(), &littlefs_config,
                                                 LITTLEFS_CUT_OPERATION, 1U, driver, &checkpoint,
                                                 &result));
    choice_driver_destroy(driver);
    return result;
}

/* The checkpoint does not settle, so the count is 0. The run reports no violation: the second cold
 * mount recovers the state that the first one recovered. */
static void test_checkpoint_without_settling_settles_no_byte(void)
{
    static const uint32_t choices[1] = {2U};
    struct checkpoint_record record = {0U, false, 0U};
    const struct scan_deferred_result result = run_littlefs_cut(choices, 1U, false, &record);

    TEST_ASSERT_EQUAL_UINT32(1U, record.calls);
    TEST_ASSERT_EQUAL_UINT64(0U, result.settled_byte_count);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
}

/* Of the 13 deferred bytes, only byte 496 is unstable and has a last read value, so the settling
 * counts 1. The run still reports no violation: the second cold mount reads byte 496 as the settled
 * 0xFF and recovers the state that the first mount recovered from the bits that its reads drew. */
static void test_checkpoint_with_settling_settles_the_one_read_unstable_byte(void)
{
    static const uint32_t choices[1] = {2U};
    struct checkpoint_record record = {0U, false, 0U};
    const struct scan_deferred_result result = run_littlefs_cut(choices, 1U, true, &record);

    TEST_ASSERT_EQUAL_UINT32(1U, record.calls);
    TEST_ASSERT_EQUAL_UINT64(1U, result.settled_byte_count);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
}

/* Byte 496 reads 0 before the checkpoint, so the settling sets its unstable bits: the byte holds
 * 0xFF with no marks, as it does after a state draw of 0 for it. The flash digest that the
 * checkpoint receives in the settling run (state 2 for byte 496) is the digest of the run whose
 * state draw for every byte is 0 and that settles nothing, because both runs leave the same bytes,
 * the same masks and the same last read values. The state draws and the first reads do not
 * program: the digests agree only when the settling comes before the checkpoint call. */
static void test_settling_comes_before_the_checkpoint_call(void)
{
    static const uint32_t unstable_byte[1] = {2U};
    struct checkpoint_record settling = {0U, false, 0U};
    struct checkpoint_record untouched = {0U, false, 0U};
    const struct scan_deferred_result settled =
        run_littlefs_cut(unstable_byte, 1U, true, &settling);
    const struct scan_deferred_result plain = run_littlefs_cut(NULL, 0U, false, &untouched);

    TEST_ASSERT_EQUAL_UINT64(1U, settled.settled_byte_count);
    TEST_ASSERT_EQUAL_UINT64(0U, plain.settled_byte_count);
    TEST_ASSERT_EQUAL_UINT32(1U, settling.calls);
    TEST_ASSERT_EQUAL_UINT32(1U, untouched.calls);
    TEST_ASSERT_EQUAL_HEX64(untouched.digest, settling.digest);
}

static void test_checkpoint_that_stops_the_run_still_reports_the_settled_bytes(void)
{
    static const uint32_t choices[1] = {2U};
    struct checkpoint_record record = {0U, true, 0U};
    const struct scan_deferred_result result = run_littlefs_cut(choices, 1U, true, &record);

    TEST_ASSERT_EQUAL_UINT32(1U, record.calls);
    TEST_ASSERT_TRUE(result.stopped);
    TEST_ASSERT_EQUAL_UINT64(1U, result.settled_byte_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.operations_after_checkpoint);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.details);
}

/* FlashDB on 16 sectors of 4096 bytes, one byte at a time, with the seed 0x20261018, and two value
 * changes allowed. Cut 156 with the choices 2, 0, 0, 1, 0 leaves a recovered state that is neither
 * complete update state (see the exploration of that cut): the first state check fails, so the run
 * never reaches its checkpoint and settles nothing. */
static void test_run_with_a_failing_first_check_settles_nothing_and_skips_the_checkpoint(void)
{
    static const struct scan_config flashdb_config = {
        .flash_geometry = {.sector_size_bytes = 4096U,
                           .sector_count = 16U,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = UINT64_C(0x20261018),
    };
    static const uint32_t violating_choices[5] = {2U, 0U, 0U, 1U, 0U};
    struct checkpoint_record record = {0U, false, 0U};
    const struct scan_checkpoint checkpoint = {
        .continue_case = record_checkpoint, .context = &record, .settle_read_unstable_bytes = true};
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(violating_choices, 5U, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(flashdb_scan_target(), &flashdb_config, 156U, 2U,
                                                 driver, &checkpoint, &result));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_UINT32(0U, record.calls);
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state is neither complete update state", result.details);
    TEST_ASSERT_EQUAL_UINT64(0U, result.settled_byte_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.operations_after_checkpoint);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_checkpoint_without_settling_settles_no_byte);
    RUN_TEST(test_checkpoint_with_settling_settles_the_one_read_unstable_byte);
    RUN_TEST(test_settling_comes_before_the_checkpoint_call);
    RUN_TEST(test_checkpoint_that_stops_the_run_still_reports_the_settled_bytes);
    RUN_TEST(test_run_with_a_failing_first_check_settles_nothing_and_skips_the_checkpoint);
    return UNITY_END();
}
