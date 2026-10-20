#include <stddef.h>
#include <stdint.h>

#include <flashdb_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* Replays of two torn-program cases that the 2026-10-19 FlashDB scan recorded, for the seeds
 * 0x20261018 and 0x20261020. Each choice sequence is the complete sequence of its record. Replacing
 * its unstable choice changed the outcome or ran the replay out of choices, so this test pins the
 * recorded sequences rather than shorter ones. */

static const struct scan_config seed_0x20261018_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_config seed_0x20261020_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261020),
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Replays one recorded torn program and checks that the cut happened and that the recovered state
 * violates the cut-atomicity rule with the recorded details. */
static void assert_recorded_torn_program_violates_cut_atomicity(const struct scan_config *config,
                                                                uint64_t cut_operation_index,
                                                                const uint32_t *choices,
                                                                size_t choice_count)
{
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(flashdb_scan_target(), config, SCAN_FAULT_TORN_PROGRAM,
                                           cut_operation_index, choices, choice_count, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_NOT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state is neither complete update state", result.details);
}

static void test_recorded_torn_program_for_seed_0x20261018_violates_cut_atomicity(void)
{
    static const uint32_t choices[] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};

    assert_recorded_torn_program_violates_cut_atomicity(&seed_0x20261018_config, 156U, choices,
                                                        sizeof(choices) / sizeof(choices[0]));
}

static void test_recorded_torn_program_for_seed_0x20261020_violates_cut_atomicity(void)
{
    static const uint32_t choices[] = {0U, 2U, 1U, 1U, 0U, 0U, 1U, 1U, 0U, 1U, 0U, 0U};

    assert_recorded_torn_program_violates_cut_atomicity(&seed_0x20261020_config, 163U, choices,
                                                        sizeof(choices) / sizeof(choices[0]));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_recorded_torn_program_for_seed_0x20261018_violates_cut_atomicity);
    RUN_TEST(test_recorded_torn_program_for_seed_0x20261020_violates_cut_atomicity);
    return UNITY_END();
}
