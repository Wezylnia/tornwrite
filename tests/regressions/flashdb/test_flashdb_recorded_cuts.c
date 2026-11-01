#include <stddef.h>
#include <stdint.h>

#include <flashdb_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* Replays of recorded FlashDB torn-program cases. The sequences for the seeds 0x20261018 and
 * 0x20261020 on the 16x4096-prog1 layout are the complete sequences of their records, and each
 * holds one unstable choice: with that choice set to 0 or 1, the replay gives another outcome or
 * runs out of choices. The shortest sequences for the seeds 0x20261019 and 0x20261020 are replayed
 * on both STM32F407 layouts, and each gives the cut_partial_value violation that the scan records
 * at its cut. */

static const struct scan_config seed_0x20261018_16x4096_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_config seed_0x20261020_16x4096_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261020),
};

static const struct scan_config seed_0x20261019_4x16384_config = {
    .flash_geometry = {.sector_size_bytes = 16384U,
                       .sector_count = 4U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261019),
};

static const struct scan_config seed_0x20261019_7x131072_config = {
    .flash_geometry = {.sector_size_bytes = 131072U,
                       .sector_count = 7U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261019),
};

static const struct scan_config seed_0x20261020_4x16384_config = {
    .flash_geometry = {.sector_size_bytes = 16384U,
                       .sector_count = 4U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261020),
};

static const struct scan_config seed_0x20261020_7x131072_config = {
    .flash_geometry = {.sector_size_bytes = 131072U,
                       .sector_count = 7U,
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

static void
test_recorded_torn_program_for_seed_0x20261018_on_16x4096_layout_violates_cut_atomicity(void)
{
    static const uint32_t choices[] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};

    assert_recorded_torn_program_violates_cut_atomicity(
        &seed_0x20261018_16x4096_config, 156U, choices, sizeof(choices) / sizeof(choices[0]));
}

static void
test_recorded_torn_program_for_seed_0x20261020_on_16x4096_layout_violates_cut_atomicity(void)
{
    static const uint32_t choices[] = {0U, 2U, 1U, 1U, 0U, 0U, 1U, 1U, 0U, 1U, 0U, 0U};

    assert_recorded_torn_program_violates_cut_atomicity(
        &seed_0x20261020_16x4096_config, 163U, choices, sizeof(choices) / sizeof(choices[0]));
}

/* Cut 47 is the one-byte program at address 64 (trace operation 47). */
static void
test_shortest_torn_program_for_seed_0x20261019_on_4x16384_layout_violates_cut_atomicity(void)
{
    static const uint32_t choices[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 0U};

    assert_recorded_torn_program_violates_cut_atomicity(
        &seed_0x20261019_4x16384_config, 47U, choices, sizeof(choices) / sizeof(choices[0]));
}

/* Cut 68 is the one-byte program at address 64 (trace operation 68). */
static void
test_shortest_torn_program_for_seed_0x20261019_on_7x131072_layout_violates_cut_atomicity(void)
{
    static const uint32_t choices[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 0U};

    assert_recorded_torn_program_violates_cut_atomicity(
        &seed_0x20261019_7x131072_config, 68U, choices, sizeof(choices) / sizeof(choices[0]));
}

/* Cut 40 is the one-byte program at address 16, the byte after the 16-byte sector header (trace
 * operation 40). */
static void
test_shortest_torn_program_for_seed_0x20261020_on_4x16384_layout_violates_cut_atomicity(void)
{
    static const uint32_t choices[] = {0U, 2U, 0U, 0U, 1U, 0U, 0U};

    assert_recorded_torn_program_violates_cut_atomicity(
        &seed_0x20261020_4x16384_config, 40U, choices, sizeof(choices) / sizeof(choices[0]));
}

/* Cut 61 is the one-byte program at address 16, the byte after the 16-byte sector header (trace
 * operation 61). */
static void
test_shortest_torn_program_for_seed_0x20261020_on_7x131072_layout_violates_cut_atomicity(void)
{
    static const uint32_t choices[] = {0U, 2U, 0U, 0U, 1U, 0U, 0U};

    assert_recorded_torn_program_violates_cut_atomicity(
        &seed_0x20261020_7x131072_config, 61U, choices, sizeof(choices) / sizeof(choices[0]));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(
        test_recorded_torn_program_for_seed_0x20261018_on_16x4096_layout_violates_cut_atomicity);
    RUN_TEST(
        test_recorded_torn_program_for_seed_0x20261020_on_16x4096_layout_violates_cut_atomicity);
    RUN_TEST(
        test_shortest_torn_program_for_seed_0x20261019_on_4x16384_layout_violates_cut_atomicity);
    RUN_TEST(
        test_shortest_torn_program_for_seed_0x20261019_on_7x131072_layout_violates_cut_atomicity);
    RUN_TEST(
        test_shortest_torn_program_for_seed_0x20261020_on_4x16384_layout_violates_cut_atomicity);
    RUN_TEST(
        test_shortest_torn_program_for_seed_0x20261020_on_7x131072_layout_violates_cut_atomicity);
    return UNITY_END();
}
