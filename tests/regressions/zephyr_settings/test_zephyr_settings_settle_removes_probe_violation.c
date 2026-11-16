#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_settings_kv/scan_target.h>

/* One torn program of the Zephyr settings store (FCB backend), replayed on the 16x4096-prog1 flash
 * with the workload of seed 0x20261018 and no preload. The configuration has the settle switch on:
 * a completed program settles the unstable bits it clears. The mixed bytes are bounded at 0, the
 * erase deviations at 1, and the value-change bound is 0. The cut is at flash operation 51, and the
 * choice sequence is 2,1. With the switch off, the same sequence fails the write probe with
 * recovery_not_writable (test_zephyr_settings_probe_write_over_unsettled_byte). With the switch on,
 * the store recovers a complete update state.
 *
 * The checkpoint does not settle the read unstable bytes, so the literals of the frontier byte are
 * its state at its first read after the checkpoint, at address 38. Operation 51 is the one-byte
 * program of address 38: the device counts 50 operations before it, and its torn index is 51. That
 * program leaves bits 0, 1, 5, 6 and 7 unstable, which is the mask 0xE3 at the read, and the choice
 * sequence 2,1 gives the byte this state. The stored value stays 0xFF until the next program of the
 * byte, operation 151, which leaves 0x1C. Settling the byte at the checkpoint would hide the settle
 * switch: with the checkpoint settling, the test passes even when the switch is forced off. */

#define CUT_OPERATION_INDEX    51U
#define FRONTIER_ADDRESS_BYTES 38U

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                             .sector_count = 16U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018),
                                          .program_settles_unstable_bits = true,
                                          .max_mixed_bytes = 0U,
                                          .max_erase_deviations = 1U};

static const uint32_t choices[] = {2U, 1U};

static const uint8_t expected_workload_value[] = {0x57U, 0x4cU, 0x56U, 0x31U, 0x18U, 0x10U,
                                                  0x26U, 0x20U, 0x01U, 0x00U, 0x00U, 0x00U,
                                                  0xe6U, 0xefU, 0xd9U, 0xdfU};

struct settled_observation {
    int continue_calls;
    uint64_t flash_digest;
    uint64_t first_values_digest;
    bool present;
    size_t value_length;
    uint8_t value[sizeof(expected_workload_value)];
    bool frontier_read_seen;
    uint32_t frontier_instance;
    struct fsim_byte_state frontier;
};

static bool observe_checkpoint(void *context, uint64_t flash_digest, uint64_t first_values_digest,
                               const uint8_t *value, size_t value_length, bool present)
{
    struct settled_observation *observation = context;
    observation->continue_calls++;
    observation->flash_digest = flash_digest;
    observation->first_values_digest = first_values_digest;
    observation->present = present;
    observation->value_length = value_length;
    if (present && value_length <= sizeof(observation->value)) {
        memcpy(observation->value, value, value_length);
    }
    return true;
}

static void observe_frontier_read(void *context, const struct fsim_device *device,
                                  uint64_t operation_index, enum fsim_trace_operation operation,
                                  uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    struct settled_observation *observation = context;
    (void)operation_index;
    if (observation->frontier_read_seen || instance < 2U ||
        operation != FSIM_TRACE_OPERATION_READ || address_bytes > FRONTIER_ADDRESS_BYTES ||
        FRONTIER_ADDRESS_BYTES >= address_bytes + length_bytes) {
        return;
    }
    if (fsim_device_get_byte_state(device, FRONTIER_ADDRESS_BYTES, &observation->frontier) !=
        FSIM_STATUS_OK) {
        return;
    }
    observation->frontier_read_seen = true;
    observation->frontier_instance = instance;
}

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_settle_switch_removes_the_probe_violation_of_sequence_2_1(void)
{
    struct choice_driver *driver = NULL;
    struct scan_preload_plan plan = {false, 0U};
    struct settled_observation observation = {0};
    struct scan_checkpoint checkpoint = {.continue_case = observe_checkpoint,
                                         .context = &observation,
                                         .settle_read_unstable_bytes = false};
    struct scan_operation_watch watch = {.operation = observe_frontier_read,
                                         .context = &observation};
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(zephyr_settings_scan_target(), &config, &plan));
    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(choices, sizeof(choices) / sizeof(choices[0]), &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case_watched(zephyr_settings_scan_target(), &config,
                                                         &plan, CUT_OPERATION_INDEX, 0U, driver,
                                                         &checkpoint, &watch, &result));
    choice_driver_destroy(driver);

    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(0U, result.settled_byte_count);
    TEST_ASSERT_EQUAL_UINT64(141U, result.operations_after_checkpoint);
    TEST_ASSERT_EQUAL_UINT64(0U, result.completed_unit_count);

    TEST_ASSERT_EQUAL_INT(1, observation.continue_calls);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x73d2d1ff6b261a52), observation.flash_digest);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0xa1fb87ecdcbbf7d6), observation.first_values_digest);
    TEST_ASSERT_TRUE(observation.present);
    TEST_ASSERT_EQUAL_UINT64(sizeof(expected_workload_value), observation.value_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_workload_value, observation.value,
                                  sizeof(expected_workload_value));

    TEST_ASSERT_TRUE(observation.frontier_read_seen);
    TEST_ASSERT_EQUAL_UINT32(2U, observation.frontier_instance);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, observation.frontier.stored_value);
    TEST_ASSERT_EQUAL_HEX8(0xE3U, observation.frontier.unstable_mask);
    TEST_ASSERT_EQUAL_HEX8(0x00U, observation.frontier.deferred_mask);
    TEST_ASSERT_EQUAL_INT(FSIM_LAST_READ_ONE, observation.frontier.last_read);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_settle_switch_removes_the_probe_violation_of_sequence_2_1);
    return UNITY_END();
}
