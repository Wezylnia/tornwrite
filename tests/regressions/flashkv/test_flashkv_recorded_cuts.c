#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashkv_kv/scan_target.h>
#include <scan/workload_sample.h>
#include <unity.h>

/* Replays of a flashkv workload sample of the durability comparison, seed 0x5A88D1C3: 24 keys, 2000
 * operations, a cold restart every 50, on 16 sectors of 4096 bytes. The restart after workload
 * operation 1100 covers the cuts 17807 to 18605. Its torn-program cuts are 18601 to 18604, and each
 * replay cuts at the last of them, flash operation 18604. Counted from the format, which is 32
 * operations, flash operation 18604 is trace operation 18636: the program of a 12-byte anchor at
 * address 57884 by the open that follows the restart after operation 1100. That address is slot 45
 * of the first anchor sector, whose 12-byte slots are programmed in order. Slot 44 is skipped, as
 * the disk format's rule for the anchor after an open requires: the slot after the one after the
 * last programmed slot, 43. The fault choice 1 selects a torn program, and the next choice, 0,
 * completes no program unit before the interrupted one, so the interrupted unit is byte 0 of the
 * anchor. Each eligible 1 to 0 transition of that unit then draws old, programmed or unstable
 * (docs/fault-model.md, "Torn program"). Each later read of the torn slot draws 0 or 1 for each of
 * its unstable bits (docs/fault-model.md, "Unstable read"). The reads of slot 45 are trace
 * operations 18682, 19435 and 19484, and they draw the pairs 1, 1; 0, 1; 0, 0 below. The sequences
 * below hold every draw of their replay. */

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
    TEST_ASSERT_EQUAL_UINT64(18604U, outcome.cut_operation_index);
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

/* Both zero bits of the first byte are unstable (choices 2, 2). The later draws 1, 1, 0, 1, 0, 0
 * are the reads of those bits, and the replay recovers the state before the interrupted restart. */
static void test_torn_anchor_with_two_unstable_bits_is_recovered(void)
{
    const uint32_t choices[11] = {18603U, 1U, 0U, 2U, 2U, 1U, 1U, 0U, 1U, 0U, 0U};

    expect_recovered(choices, 11U);
}

/* The first bit keeps its old state (choice 0) and the second is unstable (choice 2). The later
 * draws 1, 1, 0 are the reads of that bit, and the replay recovers the state before the interrupted
 * restart. */
static void test_torn_anchor_with_one_unstable_bit_is_recovered(void)
{
    const uint32_t choices[8] = {18603U, 1U, 0U, 0U, 2U, 1U, 1U, 0U};

    expect_recovered(choices, 8U);
}

/* Both bits are programmed (choices 1, 1), so no bit is unstable and no read draws. The replay
 * recovers the state before the interrupted restart. */
static void test_torn_anchor_without_an_unstable_bit_is_recovered(void)
{
    const uint32_t choices[5] = {18603U, 1U, 0U, 1U, 1U};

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
