#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <spiffs_kv/scan_target.h>
#include <spiffs_kv/spiffs_kv.h>
#include <unity.h>
#include <workload/workload.h>

/* Replays and manual runs of the recorded SPIFFS torn-program case of seed 0x20261029 with the
 * retry and the preload, cut at operation 5861 of the 16x4096-prog1 flash. The recorded choices are
 * 53 units that the torn program completes, then the state of each of the five zero bits of the
 * byte that the program interrupts, then one draw. The torn page is page 193, at offset 49408, and
 * its span-0 entry of the object index header holds the two bytes at offsets 53 and 54 of the page.
 *
 * The preload puts one filler key before the update, as the scanner's plan gives it. The state of
 * the restart and the put that the retry makes follow the scanner's order. */

static const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                              .sector_count = 16U,
                                              .read_unit_bytes = 1U,
                                              .program_unit_bytes = 1U};
static const struct scan_config config = {.flash_geometry = geometry,
                                          .workload_seed = UINT64_C(0x20261029),
                                          .retry_interrupted_update = true,
                                          .preload_before_update = true};
static const uint32_t key_id = 0x20261029U;
static const uint32_t cut_operation_index = 5861U;
static const size_t entry_address = 49408U + 53U;
static const uint32_t recorded_choices[] = {53U, 0U, 0U, 0U, 0U, 1U};
/* 55 units complete the byte that holds the high half of the entry, so the entry is whole. */
static const uint32_t complete_entry_choices[] = {55U, 0U, 0U, 0U, 0U, 1U};

void setUp(void)
{
}

void tearDown(void)
{
}

static struct choice_driver *replay_driver(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

/* Returns the number of filler puts that the scanner's preload plan gives the case. */
static uint32_t planned_filler_count(void)
{
    struct scan_preload_plan plan = {false, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(spiffs_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    return plan.filler_put_count;
}

/* Creates the flash and the file system of the case, puts the old value, puts the filler key with
 * the generations 1 to `filler_count`, arms the torn program at the recorded operation with
 * `driver`, and puts the new value, which the power cut interrupts. Returns the device, which holds
 * the cut image, and leaves the adapter alive in `*adapter_out`. */
static struct fsim_device *cut_case(struct choice_driver *driver, uint32_t filler_count,
                                    struct spiffs_kv **adapter_out)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t old_value[WL_VALUE_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
    uint8_t filler_key[WL_KEY_BYTES];
    uint8_t filler_value[WL_VALUE_BYTES];
    struct fsim_device *device = NULL;
    struct spiffs_kv *adapter = NULL;

    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(key_id, key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id, 1U, old_value));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id, 2U, new_value));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(key_id + 2U, filler_key));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_format(adapter));
    const struct kv_store store = spiffs_kv_as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), old_value, sizeof(old_value)));
    for (uint32_t generation = 1U; generation <= filler_count; ++generation) {
        TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id + 2U, generation, filler_value));
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, filler_key, sizeof(filler_key),
                                                      filler_value, sizeof(filler_value)));
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_program(device, cut_operation_index, driver));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key, sizeof(key), new_value, sizeof(new_value)));
    *adapter_out = adapter;
    return device;
}

/* Restarts the library after the cut as the scanner does: the first instance is dropped, the flash
 * is reopened, and a new instance mounts it. Then the scanner's state check reads the key. Returns
 * the status of the retried put of the new value, then destroys the instance and the device. */
static enum kv_status restart_and_retry_put(struct fsim_device *device, struct spiffs_kv *adapter,
                                            struct choice_driver *driver)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    size_t value_length = 0U;
    struct spiffs_kv *instance = adapter;

    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(key_id, key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id, 2U, new_value));
    spiffs_kv_destroy(instance);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_create(device, &instance));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_mount(instance));
    struct kv_store store = spiffs_kv_as_store(instance);
    (void)store.get(store.context, key, sizeof(key), value, sizeof(value), &value_length);
    const enum kv_status put_status =
        store.put(store.context, key, sizeof(key), new_value, sizeof(new_value));
    spiffs_kv_destroy(instance);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    fsim_device_destroy(device);
    return put_status;
}

/* Replays the recorded torn-program case with the scanner and checks the rule and the details that
 * the campaign recorded for the retried put. */
static void test_recorded_choices_replay_to_a_failed_retried_put(void)
{
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(spiffs_scan_target(), &config, SCAN_FAULT_TORN_PROGRAM,
                                           cut_operation_index, recorded_choices,
                                           sizeof(recorded_choices) / sizeof(recorded_choices[0]),
                                           &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("the interrupted update could not be put again after recovery",
                             result.details);
}

/* The span-0 entry of the torn page holds the bytes df ff at the cut: the low byte is the torn byte
 * 53 with bit 5 programmed, and the high byte at 54 is erased. Neither byte is unstable, so a read
 * with a draw of 1 returns the same bytes. */
static void test_span_zero_entry_of_the_torn_page_reads_df_ff_at_the_cut(void)
{
    static const uint32_t draw_one[] = {1U};
    struct choice_driver *driver = replay_driver(recorded_choices, 6U);
    struct spiffs_kv *adapter = NULL;
    struct fsim_device *device = cut_case(driver, planned_filler_count(), &adapter);
    uint8_t without_draw[2] = {0U};
    uint8_t with_draw[2] = {0U};
    struct choice_driver *reader = replay_driver(draw_one, 1U);

    spiffs_kv_destroy(adapter);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, reader));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, entry_address, without_draw, 2U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    TEST_ASSERT_EQUAL_HEX8(0xDFU, without_draw[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, without_draw[1]);
    TEST_ASSERT_FALSE(choice_replay_exhausted(reader));
    choice_driver_destroy(reader);
    reader = replay_driver(draw_one, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, reader));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, entry_address, with_draw, 2U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    TEST_ASSERT_EQUAL_HEX8(0xDFU, with_draw[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, with_draw[1]);
    choice_driver_destroy(reader);
    fsim_device_destroy(device);
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

/* After the cut and the restart, the put of the new value that the retry makes returns -5, the IO
 * error of the store: the update cannot be put again. */
static void test_retried_put_after_recovery_returns_io_error(void)
{
    struct choice_driver *driver = replay_driver(recorded_choices, 6U);
    struct spiffs_kv *adapter = NULL;
    struct fsim_device *device = cut_case(driver, planned_filler_count(), &adapter);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, restart_and_retry_put(device, adapter, driver));
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

/* Replays the case with 55 completed units: the high byte of the entry is programmed too, the entry
 * is whole, and the retried update commits with no violation. */
static void test_recorded_case_with_55_completed_units_reports_no_violation(void)
{
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_replay_case(spiffs_scan_target(), &config, SCAN_FAULT_TORN_PROGRAM,
                         cut_operation_index, complete_entry_choices,
                         sizeof(complete_entry_choices) / sizeof(complete_entry_choices[0]),
                         &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_NULL(result.violation_rule);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_recorded_choices_replay_to_a_failed_retried_put);
    RUN_TEST(test_span_zero_entry_of_the_torn_page_reads_df_ff_at_the_cut);
    RUN_TEST(test_retried_put_after_recovery_returns_io_error);
    RUN_TEST(test_recorded_case_with_55_completed_units_reports_no_violation);
    return UNITY_END();
}
