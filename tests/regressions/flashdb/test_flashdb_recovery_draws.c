#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashdb_kv/flashdb_kv.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <unity.h>
#include <workload/workload.h>

/* The power cut of the recorded FlashDB case for seed 0x20261018 leaves unstable status bits. Each
 * read of such a bit draws a fresh value, so the outcome after the cut depends on the draws of the
 * recovery mount. These tests pin what the mount draws decide. The draw lists are padded to a
 * length that the reads never exhaust, which the tests check. */

#define DRAW_COUNT 4096U

static const uint32_t workload_key_id = 0x20261018U;
static const uint32_t cut_draws[] = {0U, 2U};

enum recovery_outcome {
    RECOVERY_OUTCOME_OLD_VALUE,
    RECOVERY_OUTCOME_KEY_ABSENT,
    RECOVERY_OUTCOME_OTHER_VALUE
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Fills `draws` with `values`, then with `padding` up to DRAW_COUNT. */
static void fill_padded_draws(uint32_t *draws, const uint32_t *values, size_t value_count,
                              uint32_t padding)
{
    for (size_t index = 0U; index < DRAW_COUNT; ++index) {
        draws[index] = index < value_count ? values[index] : padding;
    }
}

/* Writes `old_value`, then cuts the update to `new_value` at operation 156 with the recorded draws,
 * drops the adapter and reopens the flash. The key and values have the workload's fixed sizes. */
static void cut_update_with_recorded_draws(struct fsim_device *device, const uint8_t *key,
                                           const uint8_t *old_value, const uint8_t *new_value)
{
    struct choice_driver *cut_driver = NULL;
    struct flashdb_kv *adapter = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(cut_draws, 2U, &cut_driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, cut_driver));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_format(adapter));
    struct kv_store store = flashdb_kv_as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, WL_KEY_BYTES, old_value, WL_VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(device, 156U, cut_driver));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key, WL_KEY_BYTES, new_value, WL_VALUE_BYTES));
    flashdb_kv_destroy(adapter);
    choice_driver_destroy(cut_driver);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

/* Mounts the flash that the cut left, with the mount draws, and reads the key with the get draws.
 * Returns what the read found. The draws of each phase are checked not to run out. */
static enum recovery_outcome mount_and_read_key(struct fsim_device *device,
                                                const uint32_t *mount_draws,
                                                const uint32_t *get_draws, const uint8_t *key,
                                                const uint8_t *old_value)
{
    uint8_t observed[WL_VALUE_BYTES] = {0U};
    size_t observed_length = 0U;
    struct choice_driver *mount_driver = NULL;
    struct choice_driver *get_driver = NULL;
    struct flashdb_kv *adapter = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(mount_draws, DRAW_COUNT, &mount_driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, mount_driver));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_mount(adapter));
    const bool mount_exhausted = choice_replay_exhausted(mount_driver);

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(get_draws, DRAW_COUNT, &get_driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, get_driver));
    const struct kv_store recovered = flashdb_kv_as_store(adapter);
    const enum kv_status get_status = recovered.get(recovered.context, key, WL_KEY_BYTES, observed,
                                                    sizeof(observed), &observed_length);
    const bool get_exhausted = choice_replay_exhausted(get_driver);

    enum recovery_outcome outcome = RECOVERY_OUTCOME_OTHER_VALUE;
    if (get_status == KV_STATUS_NOT_FOUND) {
        outcome = RECOVERY_OUTCOME_KEY_ABSENT;
    } else if (get_status == KV_STATUS_OK && observed_length == WL_VALUE_BYTES &&
               memcmp(observed, old_value, WL_VALUE_BYTES) == 0) {
        outcome = RECOVERY_OUTCOME_OLD_VALUE;
    }
    flashdb_kv_destroy(adapter);
    choice_driver_destroy(mount_driver);
    choice_driver_destroy(get_driver);
    TEST_ASSERT_FALSE(mount_exhausted);
    TEST_ASSERT_FALSE(get_exhausted);
    return outcome;
}

/* Cuts the update with the recorded draws, drops the adapter, reopens the flash, mounts with the
 * given values padded by `mount_padding`, and reads the key with draws of `get_padding`. Returns
 * what the read found. */
static enum recovery_outcome recover_after_cut(const uint32_t *mount_values, size_t mount_count,
                                               uint32_t mount_padding, uint32_t get_padding)
{
    static uint32_t mount_draws[DRAW_COUNT];
    static uint32_t get_draws[DRAW_COUNT];
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    uint8_t key[WL_KEY_BYTES];
    uint8_t old_value[WL_VALUE_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
    struct fsim_device *device = NULL;

    fill_padded_draws(mount_draws, mount_values, mount_count, mount_padding);
    fill_padded_draws(get_draws, NULL, 0U, get_padding);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(workload_key_id, key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(workload_key_id, 1U, old_value));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(workload_key_id, 2U, new_value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    cut_update_with_recorded_draws(device, key, old_value, new_value);
    const enum recovery_outcome outcome =
        mount_and_read_key(device, mount_draws, get_draws, key, old_value);
    fsim_device_destroy(device);
    return outcome;
}

static void test_mount_draws_of_zeros_keep_the_old_value(void)
{
    static const uint32_t mount_values[] = {0U, 0U, 0U};

    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_OLD_VALUE, recover_after_cut(mount_values, 3U, 0U, 0U));
}

static void test_mount_draws_of_ones_keep_the_old_value(void)
{
    static const uint32_t mount_values[] = {1U, 1U, 1U};

    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_OLD_VALUE, recover_after_cut(mount_values, 3U, 0U, 0U));
}

/* The same first draw as the old-value case, followed by two ones, hides the key. The get draws do
 * not change the result. */
static void test_mount_draws_of_zero_then_ones_hide_the_key_whatever_the_get_draws(void)
{
    static const uint32_t mount_values[] = {0U, 1U, 1U};

    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_KEY_ABSENT, recover_after_cut(mount_values, 3U, 0U, 0U));
    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_KEY_ABSENT, recover_after_cut(mount_values, 3U, 0U, 1U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_mount_draws_of_zeros_keep_the_old_value);
    RUN_TEST(test_mount_draws_of_ones_keep_the_old_value);
    RUN_TEST(test_mount_draws_of_zero_then_ones_hide_the_key_whatever_the_get_draws);
    return UNITY_END();
}
