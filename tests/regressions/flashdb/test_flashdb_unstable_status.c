#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashdb_kv/flashdb_kv.h>
#include <flashsim/flashsim.h>
#include <unity.h>
#include <workload/workload.h>

/* Candidate library behaviour, not a verified defect. The campaign found that after a torn program
 * during an update of an existing key, the recovered store no longer holds the key at all, although
 * the update was never acknowledged. The choice sequence below is the shortest recorded replay that
 * reproduces it; its second entry leaves a status bit unstable. Root cause in the library is still
 * open, so this test records the observed outcome instead of the expected atomic one. */

static const uint32_t recorded_choices[7] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};
static const uint32_t workload_key_id = 0x20261018U;
static const uint64_t torn_program_operation_index = 156U;

static struct fsim_device *test_device;
static struct choice_driver *test_choices;
static struct flashdb_kv *test_adapter;

void setUp(void)
{
}

void tearDown(void)
{
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static void test_unstable_status_during_update_drops_the_acknowledged_value(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    uint8_t key[WL_KEY_BYTES];
    uint8_t old_value[WL_VALUE_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
    uint8_t observed[WL_VALUE_BYTES] = {0U};
    size_t observed_length = 0U;
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(workload_key_id, key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(workload_key_id, 1U, old_value));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(workload_key_id, 2U, new_value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(recorded_choices, 7U, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, test_choices));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_format(test_adapter));

    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), old_value, sizeof(old_value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_TRUE(stats.operation_count < torn_program_operation_index);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_program(test_device, torn_program_operation_index, test_choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key, sizeof(key), new_value, sizeof(new_value)));

    bool interrupted = false;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), observed,
                                                         sizeof(observed), &observed_length));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_unstable_status_during_update_drops_the_acknowledged_value);
    return UNITY_END();
}
