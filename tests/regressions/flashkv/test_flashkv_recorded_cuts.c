#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashkv_kv/scan_target.h>
#include <scan/workload_sample.h>
#include <unity.h>

/* Replays of a flashkv workload sample of the durability comparison, seed 0x5A88D1C3: 24 keys, 2000
 * operations, a cold restart every 50, on 16 sectors of 4096 bytes. Its cut is a torn program at
 * flash operation 19324, in the restart after workload operation 1100. That program is the anchor
 * of the open's snapshot, in slot 45 of the first anchor sector: the open that was cut had skipped
 * slot 44 after its last used slot, 43. The torn program completes no unit before its first byte,
 * and that byte has two zero bits to program: the recorded sample leaves both unstable (choices 2,
 * 2), and each later read of them draws 0 or 1 (docs/fault-model.md, "Torn program" and "Unstable
 * read"). The next open skips slot 44 again and programs its anchor into slot 45, which then does
 * not read back. After the cut, each read of slot 45 draws once for each unstable bit: the scan of
 * the open, the read-back of the anchor that the open programs over it, and the scan of the second
 * cold mount of the oracle. The sequences below hold every draw of the replay. */

static const struct scan_workload_config sample_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x5A88D1C3),
    .key_count = 24U,
    .operation_count = 2000U,
    .restart_interval = 50U,
    .sample_count = 1U,
};

#define RECOVERED_DETAILS "recovered state matches the state before the interrupted step"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Replays the sample with the choices and checks the cut, the step it interrupts and the outcome.
 */
static void expect_recovered(const uint32_t *choices, size_t choice_count)
{
    struct choice_driver *driver = NULL;
    struct scan_workload_outcome outcome = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(choices, choice_count, &driver));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_run_workload_sample(flashkv_scan_target(), &sample_config, driver, &outcome));
    TEST_ASSERT_EQUAL_UINT64(19324U, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(SCAN_FAULT_TORN_PROGRAM, outcome.fault_model);
    TEST_ASSERT_EQUAL_UINT64(1100U, outcome.interrupted_operation);
    TEST_ASSERT_EQUAL_INT(SCAN_WORKLOAD_STEP_RESTART, outcome.interrupted_step);
    TEST_ASSERT_NULL(outcome.rule);
    TEST_ASSERT_EQUAL_STRING(RECOVERED_DETAILS, outcome.details);
    TEST_ASSERT_EQUAL_UINT(choice_count, outcome.choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(choices, outcome.choices, choice_count);
    scan_workload_outcome_destroy(&outcome);
    choice_driver_destroy(driver);
}

/* The recorded sample: both bits unstable, read as 1, 1 by the open's scan, so slot 45 reads
 * erased, and as 0, 1 by the read-back of the anchor programmed over it. The open switches to the
 * second anchor sector and recovers the state before the restart; the second cold mount reads them
 * as 0, 0, so slot 45 reads as a torn anchor there. */
static void test_torn_anchor_with_two_unstable_bits_is_recovered(void)
{
    const uint32_t choices[11] = {19323U, 1U, 0U, 2U, 2U, 1U, 1U, 0U, 1U, 0U, 0U};

    expect_recovered(choices, 11U);
}

/* One unstable bit is enough: the first bit keeps its old state, the second is unstable and reads
 * as 1 in the open's scan and in the read-back, where the anchor holds 0, and as 0 in the second
 * cold mount. */
static void test_torn_anchor_with_one_unstable_bit_is_recovered(void)
{
    const uint32_t choices[8] = {19323U, 1U, 0U, 0U, 2U, 1U, 1U, 0U};

    expect_recovered(choices, 8U);
}

/* The neighbour without an unstable bit: both bits programmed, so slot 45 reads as a torn anchor,
 * the open writes its anchor after it, and no read draws. */
static void test_torn_anchor_without_an_unstable_bit_is_recovered(void)
{
    const uint32_t choices[5] = {19323U, 1U, 0U, 1U, 1U};

    expect_recovered(choices, 5U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_torn_anchor_with_two_unstable_bits_is_recovered);
    RUN_TEST(test_torn_anchor_with_one_unstable_bit_is_recovered);
    RUN_TEST(test_torn_anchor_without_an_unstable_bit_is_recovered);
    return UNITY_END();
}
