#include <stdbool.h>
#include <stdint.h>

#include <littlefs_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

static const struct scan_config replay_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* The scan record for LittleFS at cut 30 with choice sequence [1] is a clean cut whose recovered
 * state matches a complete update. Replaying it yields the same outcome. */
static void test_replayed_clean_cut_reproduces_the_recorded_outcome(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

/* A clean cut draws its phase when it is armed. An empty sequence is one value short, so arming
 * fails as a device error and the sequence is reported as exhausted. */
static void test_replay_reports_a_sequence_that_runs_out(void)
{
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 30U, NULL, 0U, &result));
    TEST_ASSERT_TRUE(result.choices_exhausted);
}

static void test_replay_refuses_invalid_arguments(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 0U, choices, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_TORN_ERASE, 30U, choices, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 30U, NULL, 1U, &result));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_replayed_clean_cut_reproduces_the_recorded_outcome);
    RUN_TEST(test_replay_reports_a_sequence_that_runs_out);
    RUN_TEST(test_replay_refuses_invalid_arguments);
    return UNITY_END();
}
