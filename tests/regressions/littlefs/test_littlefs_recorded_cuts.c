#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <littlefs_kv/littlefs_kv.h>
#include <littlefs_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <workload/workload.h>

/* Replays and manual runs of the recorded LittleFS torn-program case of seed 0x2026102F, cut at
 * operation 193 of an 8x256-prog16 flash. The recorded choices are 8 units that the torn program
 * completes, then the state of each of the three zero bits of the CRC word of the commit at offset
 * 122 (2 leaves a bit unstable), then the draws of the later reads of the unstable bits. A draw of
 * 0 reads the bit as 0 and a draw of 1 reads it as the stored 1. The CRC word is at offsets 126 to
 * 129. Operations are counted from the creation of the device, as the scanner counts them.
 *
 * The CRC test reads the cut image. The probe test restarts the library after the cut and runs the
 * scanner's steps in the scanner's order, so that the reads draw the recorded choices in the same
 * order. */

/* The read unit of the flash is 16 bytes, so the CRC word is read in two whole units. */
#define LFS_READ_UNIT_BYTES   16U
#define RECORDED_CHOICE_COUNT 31U

static const struct fsim_geometry geometry = {.sector_size_bytes = 256U,
                                              .sector_count = 8U,
                                              .read_unit_bytes = 16U,
                                              .program_unit_bytes = 16U};
static const struct lfs_kv_geometry lfs_geometry = {
    .block_size_bytes = 256U, .block_count = 8U, .read_size_bytes = 16U, .program_size_bytes = 16U};
static const struct scan_config config = {.flash_geometry = geometry,
                                          .workload_seed = UINT64_C(0x2026102F)};
static const uint32_t key_id = 0x2026102FU;
static const uint32_t probe_key_id = 0x20261030U;
static const uint32_t cut_operation_index = 193U;
static const uint32_t recorded_choices[] = {8U, 2U, 2U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                            0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                            0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U};
/* The recorded choices with the three zero bits of the CRC word programmed (1) instead of unstable
 * (2): the stored word is then intact and no read of it draws a value. */
static const uint32_t neighbour_choices[] = {8U, 1U, 1U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                             0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                             0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U};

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

/* Creates the flash and the LittleFS of the case, puts the old value, arms the torn program at the
 * recorded operation with `driver`, and puts the new value, which the power cut interrupts. Returns
 * the device, which holds the cut image, and leaves the adapter alive in `*adapter_out`. */
static struct fsim_device *cut_case(struct choice_driver *driver, struct lfs_kv **adapter_out)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t old_value[WL_VALUE_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
    struct fsim_device *device = NULL;
    struct lfs_kv *adapter = NULL;

    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(key_id, key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id, 1U, old_value));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id, 2U, new_value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_create(device, &lfs_geometry, &adapter));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_format_and_mount(adapter));
    const struct kv_store store = lfs_kv_as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), old_value, sizeof(old_value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_program(device, cut_operation_index, driver));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key, sizeof(key), new_value, sizeof(new_value)));
    *adapter_out = adapter;
    return device;
}

/* Reads `length` bytes at `address` of the cut image with the draws of `values`. */
static void read_with_draws(struct fsim_device *device, size_t address, const uint32_t *values,
                            size_t value_count, uint8_t *buffer, size_t length)
{
    struct choice_driver *driver = replay_driver(values, value_count);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, address, buffer, length));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

/* Restarts the library after the cut as the scanner does, then runs the scanner's state check, its
 * second cold mount and its write probe: the probe key is read, put, read back and removed. Stores
 * the status of the put and of the read-back in the two outputs, then destroys the adapter and the
 * device. */
static void restart_and_probe(struct fsim_device *device, struct lfs_kv *adapter,
                              struct choice_driver *driver, enum kv_status *put_out,
                              enum kv_status *read_back_out)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t probe_key[WL_KEY_BYTES];
    uint8_t probe_value[WL_VALUE_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    uint8_t observed[WL_VALUE_BYTES];
    size_t value_length = 0U;
    size_t observed_length = 0U;
    struct lfs_kv *instance = adapter;

    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(key_id, key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(probe_key_id, probe_key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(probe_key_id, 1U, probe_value));

    lfs_kv_destroy(instance);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_create(device, &lfs_geometry, &instance));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_mount(instance));
    struct kv_store store = lfs_kv_as_store(instance);
    (void)store.get(store.context, key, sizeof(key), value, sizeof(value), &value_length);
    (void)store.get(store.context, key, sizeof(key), value, sizeof(value), &value_length);
    lfs_kv_destroy(instance);
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_create(device, &lfs_geometry, &instance));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK, lfs_kv_mount(instance));
    store = lfs_kv_as_store(instance);
    (void)store.get(store.context, key, sizeof(key), value, sizeof(value), &value_length);
    (void)store.get(store.context, probe_key, sizeof(probe_key), observed, sizeof(observed),
                    &observed_length);
    *put_out =
        store.put(store.context, probe_key, sizeof(probe_key), probe_value, sizeof(probe_value));
    *read_back_out = store.get(store.context, probe_key, sizeof(probe_key), observed,
                               sizeof(observed), &observed_length);
    (void)store.remove(store.context, probe_key, sizeof(probe_key));
    lfs_kv_destroy(instance);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    fsim_device_destroy(device);
}

/* Replays the recorded torn-program case with the scanner and checks the rule and the details that
 * the campaign recorded. */
static void test_recorded_choices_replay_to_a_write_probe_failure(void)
{
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(littlefs_scan_target(), &config, SCAN_FAULT_TORN_PROGRAM,
                                           cut_operation_index, recorded_choices,
                                           sizeof(recorded_choices) / sizeof(recorded_choices[0]),
                                           &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("store could not write, read back and remove the probe key",
                             result.details);
}

/* The CRC word of the commit at offset 122 holds the stored bytes 45 2b ff ff at the cut. Its three
 * unstable bits, bits 20, 25 and 29 of the word, read as 0 with draws of 0 (bytes 45 2b ef dd) and
 * as 1 with draws of 1 (bytes 45 2b ff ff). Their mask is 00 00 10 22. */
static void test_crc_word_at_the_cut_reads_two_values_that_differ_in_bits_20_25_and_29(void)
{
    static const uint32_t zero_draws[] = {0U, 0U, 0U};
    static const uint32_t one_draws[] = {1U, 1U, 1U};
    struct choice_driver *driver = replay_driver(recorded_choices, RECORDED_CHOICE_COUNT);
    struct lfs_kv *adapter = NULL;
    struct fsim_device *device = cut_case(driver, &adapter);
    uint8_t low_unit[LFS_READ_UNIT_BYTES] = {0U};
    uint8_t zero_unit[LFS_READ_UNIT_BYTES] = {0U};
    uint8_t one_unit[LFS_READ_UNIT_BYTES] = {0U};

    lfs_kv_destroy(adapter);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    read_with_draws(device, 112U, NULL, 0U, low_unit, sizeof(low_unit));
    read_with_draws(device, 128U, zero_draws, 3U, zero_unit, sizeof(zero_unit));
    read_with_draws(device, 128U, one_draws, 3U, one_unit, sizeof(one_unit));
    TEST_ASSERT_EQUAL_HEX8(0x45U, low_unit[14]);
    TEST_ASSERT_EQUAL_HEX8(0x2BU, low_unit[15]);
    TEST_ASSERT_EQUAL_HEX8(0xEFU, zero_unit[0]);
    TEST_ASSERT_EQUAL_HEX8(0xDDU, zero_unit[1]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, one_unit[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, one_unit[1]);
    TEST_ASSERT_EQUAL_HEX8(0x10U, zero_unit[0] ^ one_unit[0]);
    TEST_ASSERT_EQUAL_HEX8(0x22U, zero_unit[1] ^ one_unit[1]);
    fsim_device_destroy(device);
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

/* After the cut and the scanner's restart, the probe put succeeds and the read-back of the probe
 * key finds nothing: the write is lost after the compaction. */
static void test_write_probe_put_succeeds_and_read_back_is_not_found(void)
{
    struct choice_driver *driver = replay_driver(recorded_choices, RECORDED_CHOICE_COUNT);
    struct lfs_kv *adapter = NULL;
    struct fsim_device *device = cut_case(driver, &adapter);
    enum kv_status put_status = KV_STATUS_IO_ERROR;
    enum kv_status read_back_status = KV_STATUS_IO_ERROR;

    restart_and_probe(device, adapter, driver, &put_status, &read_back_status);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_status);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, read_back_status);
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

/* Replays the case with the three CRC bits programmed instead of unstable: the stored word is
 * intact, no read of it draws a value, and the replay reports no violation. */
static void test_crc_bits_programmed_at_the_cut_reports_no_violation(void)
{
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(littlefs_scan_target(), &config, SCAN_FAULT_TORN_PROGRAM,
                                           cut_operation_index, neighbour_choices,
                                           sizeof(neighbour_choices) / sizeof(neighbour_choices[0]),
                                           &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_NULL(result.violation_rule);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_recorded_choices_replay_to_a_write_probe_failure);
    RUN_TEST(test_crc_word_at_the_cut_reads_two_values_that_differ_in_bits_20_25_and_29);
    RUN_TEST(test_write_probe_put_succeeds_and_read_back_is_not_found);
    RUN_TEST(test_crc_bits_programmed_at_the_cut_reports_no_violation);
    return UNITY_END();
}
