#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <unity.h>
#include <workload/workload.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zephyr_nvs_kv/zephyr_nvs_kv.h>

/* Replays of the shortest choice sequences of two Zephyr NVS cases that tear the CRC byte of the
 * entry at offset 4064, and of a neighbour that passes, for the workload seeds 539365417 (plain
 * update) and 539365415 (retried update). The workload key is the seed's low 32 bits, so the key
 * ids are 0x20261029 and 0x20261027, and the entry's id byte is 0x29 and 0x27.
 *
 * The entry is eight bytes: the id, the offset, the length, the part and the CRC at offset 7. A
 * torn program of the entry completes its first seven bytes (choice 7), then draws one choice for
 * each zero bit of the CRC byte that it changes, least significant bit first: 0 leaves the bit
 * erased, 1 programs it and 2 leaves it unstable. Each read of an unstable bit draws 0 or 1
 * (docs/fault-model.md, "Torn program" and "Unstable read"). The entry's CRC is valid only when
 * both unstable bits of the plain case read 0, the value 0x2D; the two bits are bit 4 and bit 6.
 *
 * The tear of the plain case draws 1, 2, 2 and 1 for the four bits, so bits 4 and 6 are unstable.
 * Its seven reads of the CRC byte draw (0,0), (0,0), (1,0), (0,0), (0,0), (0,0) and (0,1). The
 * second cold mount's read of the CRC byte, the seventh, draws bit 6 as 1, which fails the check,
 * so the mount that the first cold mount copied and the second one read different values.
 *
 * The retried case tears the same entry with bits 4 and 6 unstable at draws 2 and 2. The retried
 * put then finds no new value, which the replay reports as confirmed_write_missing. */

#define PLAIN_SEED           UINT64_C(539365417)
#define RETRY_SEED           UINT64_C(539365415)
#define TEAR_OPERATION_INDEX 811U
#define ENTRY_OFFSET_BYTES   4064L
#define ENTRY_BYTES          8U
#define DEVICE_BYTES         65536L
#define IMAGE_TRAILER_BYTES  4L
#define SAVED_IMAGE_PATH     "zephyr-nvs-torn-entry.img"

#define RECOVERED_DETAILS "recovered state matches a complete update state"

static const struct scan_config plain_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = PLAIN_SEED,
};

static const struct scan_config retry_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = RETRY_SEED,
    .retry_interrupted_update = true,
};

static const uint32_t plain_tear[] = {7U, 1U, 2U, 2U, 1U, 0U, 0U, 0U, 0U, 1U,
                                      0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U};
static const uint32_t retry_tear[] = {7U, 1U, 2U, 1U, 2U, 1U, 0U, 0U,
                                      0U, 0U, 0U, 1U, 0U, 0U, 0U, 1U};

/* The plain case with the last read of the CRC byte drawing (0,0), followed by four more choices
 * for the reads that the changed draw makes. */
static const uint32_t plain_neighbour[] = {7U, 1U, 2U, 2U, 1U, 0U, 0U, 0U, 0U, 1U, 0U, 0U,
                                           0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};

static struct fsim_device *test_device;
static struct zephyr_nvs_kv *test_adapter;
static struct choice_driver *test_choices;

void setUp(void)
{
}

void tearDown(void)
{
    if (test_choices != NULL) {
        choice_driver_destroy(test_choices);
        test_choices = NULL;
    }
    if (test_adapter != NULL) {
        zephyr_nvs_kv_destroy(test_adapter);
        test_adapter = NULL;
    }
    if (test_device != NULL) {
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

/* Replays one case and returns its result; the cut happens and the choices do not run out. */
static struct scan_replay_result replay(const struct scan_config *config,
                                        enum scan_fault_model fault_model,
                                        uint64_t cut_operation_index, const uint32_t *choices,
                                        size_t choice_count)
{
    struct scan_replay_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(zephyr_nvs_scan_target(), config, fault_model,
                                           cut_operation_index, choices, choice_count, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    return result;
}

/* Replays one case and asserts that it violates `rule` with `details`. */
static void expect_violation(const struct scan_config *config, enum scan_fault_model fault_model,
                             uint64_t cut_operation_index, const uint32_t *choices,
                             size_t choice_count, const char *rule, const char *details)
{
    const struct scan_replay_result result =
        replay(config, fault_model, cut_operation_index, choices, choice_count);
    TEST_ASSERT_EQUAL_STRING(rule, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(details, result.details);
}

/* Replays one case and asserts that it violates no rule and ends with `details`. */
static void expect_pass(const struct scan_config *config, enum scan_fault_model fault_model,
                        uint64_t cut_operation_index, const uint32_t *choices, size_t choice_count,
                        const char *details)
{
    const struct scan_replay_result result =
        replay(config, fault_model, cut_operation_index, choices, choice_count);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(details, result.details);
}

/* Reads `length` bytes of the saved image at `offset` bytes from its start. */
static void read_image_bytes(FILE *file, long offset, uint8_t *buffer, size_t length)
{
    TEST_ASSERT_EQUAL_INT(0, fseek(file, offset, SEEK_SET));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)length, (uint64_t)fread(buffer, 1U, length, file));
}

/* Reads the stored bytes and the unstable masks of the entry at offset 4064 from the saved image.
 * The image ends with the unstable masks, the stored bytes and a four-byte trailer, and the device
 * has one 65536-byte region of each. */
static void read_saved_entry(uint8_t stored[ENTRY_BYTES], uint8_t masks[ENTRY_BYTES])
{
    FILE *file = fopen(SAVED_IMAGE_PATH, "rb");
    if (file == NULL) {
        TEST_FAIL_MESSAGE("the saved image could not be opened");
        return;
    }
    TEST_ASSERT_EQUAL_INT(0, fseek(file, 0L, SEEK_END));
    const long size = ftell(file);
    const long stored_offset = size - IMAGE_TRAILER_BYTES - DEVICE_BYTES;
    const long mask_offset = stored_offset - DEVICE_BYTES;
    read_image_bytes(file, stored_offset + ENTRY_OFFSET_BYTES, stored, ENTRY_BYTES);
    read_image_bytes(file, mask_offset + ENTRY_OFFSET_BYTES, masks, ENTRY_BYTES);
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
    TEST_ASSERT_EQUAL_INT(0, remove(SAVED_IMAGE_PATH));
}

/* Writes the update's first value, then tears the update's second value at operation 811 with
 * `choices`, and saves the device, which holds the state the power cut left. */
static void tear_update_and_save(uint32_t key_id, const uint32_t *choices, size_t choice_count)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK,
                          zephyr_nvs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_NVS_KV_STATUS_OK, zephyr_nvs_kv_format(test_adapter));

    uint8_t key[WL_KEY_BYTES];
    uint8_t nvs_key[ZEPHYR_NVS_KV_KEY_BYTES];
    uint8_t old_value[WL_VALUE_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(key_id, key));
    /* The scan target gives NVS the low two bytes of the workload key, then two zero bytes. */
    nvs_key[0] = key[0];
    nvs_key[1] = key[1];
    nvs_key[2] = 0U;
    nvs_key[3] = 0U;
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id, 1U, old_value));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id, 2U, new_value));
    const struct kv_store store = zephyr_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, nvs_key, ZEPHYR_NVS_KV_KEY_BYTES,
                                                  old_value, WL_VALUE_BYTES));

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(choices, choice_count, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              test_device, TEAR_OPERATION_INDEX, test_choices));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_IO_ERROR,
        store.put(store.context, nvs_key, ZEPHYR_NVS_KV_KEY_BYTES, new_value, WL_VALUE_BYTES));
    bool interrupted = false;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);

    zephyr_nvs_kv_destroy(test_adapter);
    test_adapter = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_save_image(test_device, SAVED_IMAGE_PATH));
}

/* The torn entry of the plain case: the first seven bytes are complete, and the CRC byte keeps its
 * stored bit 4 and bit 6 as unstable, with the masks of those bits set. */
static void test_torn_entry_of_the_plain_case_keeps_two_unstable_crc_bits(void)
{
    static const uint8_t expected_stored[ENTRY_BYTES] = {0x29U, 0x10U, 0x10U, 0x00U,
                                                         0x10U, 0x00U, 0xFFU, 0x7DU};
    static const uint8_t expected_masks[ENTRY_BYTES] = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0x50U};
    uint8_t stored[ENTRY_BYTES];
    uint8_t masks[ENTRY_BYTES];
    tear_update_and_save(0x20261029U, plain_tear, sizeof(plain_tear) / sizeof(plain_tear[0]));
    read_saved_entry(stored, masks);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_stored, stored, ENTRY_BYTES);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_masks, masks, ENTRY_BYTES);
}

/* The torn entry of the retried case, with the id byte 0x27 and its own CRC byte. */
static void test_torn_entry_of_the_retried_case_keeps_two_unstable_crc_bits(void)
{
    static const uint8_t expected_stored[ENTRY_BYTES] = {0x27U, 0x10U, 0x10U, 0x00U,
                                                         0x10U, 0x00U, 0xFFU, 0x5BU};
    static const uint8_t expected_masks[ENTRY_BYTES] = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0x50U};
    uint8_t stored[ENTRY_BYTES];
    uint8_t masks[ENTRY_BYTES];
    tear_update_and_save(0x20261027U, retry_tear, sizeof(retry_tear) / sizeof(retry_tear[0]));
    read_saved_entry(stored, masks);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_stored, stored, ENTRY_BYTES);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_masks, masks, ENTRY_BYTES);
}

/* The plain case: the first cold mount reads the CRC byte as valid and copies the new value, and
 * the second cold mount reads bit 6 as 1, so its read of the entry fails. */
static void test_plain_case_replays_to_a_second_mount_that_differs(void)
{
    expect_violation(&plain_config, SCAN_FAULT_TORN_PROGRAM, TEAR_OPERATION_INDEX, plain_tear,
                     sizeof(plain_tear) / sizeof(plain_tear[0]), "mount_divergence",
                     "second cold mount differs from the first");
}

/* The retried case: the retried put finds no new value after the tear. */
static void test_retried_case_replays_to_a_new_value_that_is_missing(void)
{
    expect_violation(&retry_config, SCAN_FAULT_TORN_PROGRAM, TEAR_OPERATION_INDEX, retry_tear,
                     sizeof(retry_tear) / sizeof(retry_tear[0]), "confirmed_write_missing",
                     "retried update does not hold the new value");
}

/* The neighbour: the last read of the CRC byte draws (0,0) instead of (0,1), so the second cold
 * mount reads a valid entry and the recovered state matches a complete update state. The neighbour
 * has 23 choices: the 19 of the case with the last one set to 0, and four more zeros for the reads
 * that the changed draw adds. */
static void test_neighbour_whose_last_crc_read_is_zero_passes(void)
{
    expect_pass(&plain_config, SCAN_FAULT_TORN_PROGRAM, TEAR_OPERATION_INDEX, plain_neighbour,
                sizeof(plain_neighbour) / sizeof(plain_neighbour[0]), RECOVERED_DETAILS);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_torn_entry_of_the_plain_case_keeps_two_unstable_crc_bits);
    RUN_TEST(test_torn_entry_of_the_retried_case_keeps_two_unstable_crc_bits);
    RUN_TEST(test_plain_case_replays_to_a_second_mount_that_differs);
    RUN_TEST(test_retried_case_replays_to_a_new_value_that_is_missing);
    RUN_TEST(test_neighbour_whose_last_crc_read_is_zero_passes);
    return UNITY_END();
}
