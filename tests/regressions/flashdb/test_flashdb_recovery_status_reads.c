#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashdb_kv/flashdb_kv.h>
#include <flashdb_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <unity.h>
#include <workload/workload.h>

/* Each of the two recorded FlashDB torn programs leaves one unstable status bit: in the old
 * record's status byte at 0x10 for seed 0x20261018, and in the new record's status byte at 0x40 for
 * seed 0x20261020. Each read of that bit draws a fresh value. These tests record the recovery
 * mount's reads of the unstable byte and all of its programs, and change one draw at a time to show
 * which reads decide the recovered state. Draw lists are padded with zeros to a length that the
 * reads never exhaust, which the tests check. */

#define DRAW_COUNT     64U
#define EVENT_CAPACITY 32U

struct recorded_cut {
    uint64_t workload_seed;
    uint32_t key_id;
    uint64_t cut_operation_index;
};

struct flash_event {
    enum fsim_trace_operation operation;
    uint64_t address;
    uint64_t length;
};

struct event_log {
    uint64_t watched_address;
    struct flash_event events[EVENT_CAPACITY];
    size_t count;
    bool overflowed;
};

struct cut_image {
    struct fsim_device *device;
    uint8_t key[WL_KEY_BYTES];
    uint8_t old_value[WL_VALUE_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
};

enum recovery_outcome {
    RECOVERY_OUTCOME_OLD_VALUE,
    RECOVERY_OUTCOME_NEW_VALUE,
    RECOVERY_OUTCOME_KEY_ABSENT,
    RECOVERY_OUTCOME_OTHER
};

static const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                              .sector_count = 16U,
                                              .read_unit_bytes = 1U,
                                              .program_unit_bytes = 1U};
static const struct recorded_cut old_status_cut = {UINT64_C(0x20261018), 0x20261018U, 156U};
static const struct recorded_cut new_status_cut = {UINT64_C(0x20261020), 0x20261020U, 163U};
static const struct recorded_cut write_status_cut = {UINT64_C(0x2026102D), 0x2026102DU, 163U};
static const struct recorded_cut pre_delete_status_cut = {UINT64_C(0x20261027), 0x20261027U, 156U};
static const uint32_t cut_draws[] = {0U, 2U};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Records every program and erase, and every read that covers the watched byte. */
static void record_event(void *context, uint64_t operation_index,
                         enum fsim_trace_operation operation, uint64_t address_bytes,
                         uint64_t length_bytes)
{
    struct event_log *log = context;
    (void)operation_index;
    const bool covers_watched_byte = address_bytes <= log->watched_address &&
                                     log->watched_address - address_bytes < length_bytes;
    if (operation == FSIM_TRACE_OPERATION_READ && !covers_watched_byte) {
        return;
    }
    if (log->count == EVENT_CAPACITY) {
        log->overflowed = true;
        return;
    }
    log->events[log->count] = (struct flash_event){operation, address_bytes, length_bytes};
    ++log->count;
}

/* Formats a device, stores the old value, cuts the update of the key at the recorded operation with
 * the recorded cut draws, drops the adapter, and reopens the flash. */
static void cut_update(const struct recorded_cut *cut, struct cut_image *image)
{
    struct choice_driver *driver = NULL;
    struct flashdb_kv *adapter = NULL;

    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(cut->key_id, image->key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(cut->key_id, 1U, image->old_value));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(cut->key_id, 2U, image->new_value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &image->device));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(cut_draws, 2U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(image->device, driver));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(image->device, &adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_format(adapter));
    const struct kv_store store = flashdb_kv_as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, image->key, sizeof(image->key),
                                                  image->old_value, sizeof(image->old_value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              image->device, cut->cut_operation_index, driver));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, image->key, sizeof(image->key), image->new_value,
                                    sizeof(image->new_value)));
    flashdb_kv_destroy(adapter);
    const bool exhausted = choice_replay_exhausted(driver);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(image->device, NULL));
    choice_driver_destroy(driver);
    TEST_ASSERT_FALSE(exhausted);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(image->device));
}

/* Reads one byte of the cut image with the given draws, which may be none. */
static uint8_t read_byte(const struct cut_image *image, size_t address, const uint32_t *draws,
                         size_t draw_count)
{
    struct choice_driver *driver = NULL;
    uint8_t value = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(draws, draw_count, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(image->device, driver));
    const enum fsim_status read_status = fsim_read(image->device, address, &value, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(image->device, NULL));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    return value;
}

static enum recovery_outcome classify(const struct cut_image *image, enum kv_status get_status,
                                      const uint8_t *observed, size_t observed_length)
{
    if (get_status == KV_STATUS_NOT_FOUND) {
        return RECOVERY_OUTCOME_KEY_ABSENT;
    }
    if (get_status != KV_STATUS_OK || observed_length != WL_VALUE_BYTES) {
        return RECOVERY_OUTCOME_OTHER;
    }
    if (memcmp(observed, image->old_value, WL_VALUE_BYTES) == 0) {
        return RECOVERY_OUTCOME_OLD_VALUE;
    }
    return memcmp(observed, image->new_value, WL_VALUE_BYTES) == 0 ? RECOVERY_OUTCOME_NEW_VALUE
                                                                   : RECOVERY_OUTCOME_OTHER;
}

/* Mounts the cut image with `values` padded by zeros, records the mount's events in `log`, then
 * reads the key with the draws that follow. Destroys the device and returns what the read found. */
static enum recovery_outcome recover(struct cut_image *image, const uint32_t *values,
                                     size_t value_count, struct event_log *log)
{
    static uint32_t draws[DRAW_COUNT];
    struct choice_driver *driver = NULL;
    struct flashdb_kv *adapter = NULL;
    uint8_t observed[WL_VALUE_BYTES] = {0U};
    size_t observed_length = 0U;

    for (size_t index = 0U; index < DRAW_COUNT; ++index) {
        draws[index] = index < value_count ? values[index] : 0U;
    }
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(draws, DRAW_COUNT, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(image->device, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(image->device, record_event, log));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(image->device, &adapter));
    const enum flashdb_kv_status mount_status = flashdb_kv_mount(adapter);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(image->device, NULL, NULL));
    const struct kv_store store = flashdb_kv_as_store(adapter);
    const enum kv_status get_status = store.get(store.context, image->key, sizeof(image->key),
                                                observed, sizeof(observed), &observed_length);
    flashdb_kv_destroy(adapter);
    const bool exhausted = choice_replay_exhausted(driver);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(image->device, NULL));
    choice_driver_destroy(driver);
    const enum recovery_outcome outcome = classify(image, get_status, observed, observed_length);
    fsim_device_destroy(image->device);
    image->device = NULL;
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, mount_status);
    TEST_ASSERT_FALSE(exhausted);
    TEST_ASSERT_FALSE(log->overflowed);
    return outcome;
}

static void assert_events(const struct flash_event *expected, size_t expected_count,
                          const struct event_log *log)
{
    TEST_ASSERT_EQUAL_UINT64(expected_count, log->count);
    for (size_t index = 0U; index < expected_count; ++index) {
        TEST_ASSERT_EQUAL_INT(expected[index].operation, log->events[index].operation);
        TEST_ASSERT_EQUAL_UINT64(expected[index].address, log->events[index].address);
        TEST_ASSERT_EQUAL_UINT64(expected[index].length, log->events[index].length);
    }
}

/* The cut stops the one-bit PRE_DELETE program of the old record's status (WRITE 0x3F to
 * PRE_DELETE 0x1F): the byte reads as PRE_DELETE with draw 0 and as WRITE with draw 1. */
static void test_cut_of_the_pre_delete_program_leaves_the_old_status_unstable(void)
{
    static const uint32_t zero[] = {0U};
    static const uint32_t one[] = {1U};
    struct cut_image image = {0};

    cut_update(&old_status_cut, &image);

    TEST_ASSERT_EQUAL_HEX8(0x1FU, read_byte(&image, 0x10U, zero, 1U));
    TEST_ASSERT_EQUAL_HEX8(0x3FU, read_byte(&image, 0x10U, one, 1U));
    fsim_device_destroy(image.device);
}

/* With draws 0,1,1 the mount reads the old status three times. The first read sees PRE_DELETE and
 * starts the recovery of the old record; the third sees WRITE, the record counts as its own
 * completed copy, and the mount marks it deleted without writing a copy. */
static void test_mount_deletes_the_old_record_when_a_later_read_sees_write(void)
{
    static const uint32_t draws[] = {0U, 1U, 1U, 0U, 0U};
    static const struct flash_event expected[] = {
        {FSIM_TRACE_OPERATION_READ, 0x10U, 24U},   {FSIM_TRACE_OPERATION_READ, 0x10U, 24U},
        {FSIM_TRACE_OPERATION_READ, 0x10U, 24U},   {FSIM_TRACE_OPERATION_PROGRAM, 0x10U, 1U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x01U, 1U},
    };
    struct cut_image image = {0};
    struct event_log log = {.watched_address = 0x10U};

    cut_update(&old_status_cut, &image);

    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_KEY_ABSENT, recover(&image, draws, 5U, &log));
    assert_events(expected, sizeof(expected) / sizeof(expected[0]), &log);
}

/* Changing only the third draw to 0 makes the third read see PRE_DELETE: the mount copies the old
 * record to 0x40 before it deletes the original, and the old value survives. */
static void test_third_old_status_read_decides_between_a_copy_and_a_loss(void)
{
    static const uint32_t draws[] = {0U, 1U, 0U};
    static const struct flash_event expected[] = {
        {FSIM_TRACE_OPERATION_READ, 0x10U, 24U},    {FSIM_TRACE_OPERATION_READ, 0x10U, 24U},
        {FSIM_TRACE_OPERATION_READ, 0x10U, 24U},    {FSIM_TRACE_OPERATION_PROGRAM, 0x40U, 1U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x44U, 32U}, {FSIM_TRACE_OPERATION_PROGRAM, 0x64U, 12U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x40U, 1U},  {FSIM_TRACE_OPERATION_PROGRAM, 0x10U, 1U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x01U, 1U},
    };
    struct cut_image image = {0};
    struct event_log log = {.watched_address = 0x10U};

    cut_update(&old_status_cut, &image);

    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_OLD_VALUE, recover(&image, draws, 3U, &log));
    assert_events(expected, sizeof(expected) / sizeof(expected[0]), &log);
}

/* Changing only the second draw leaves the loss in place: the second read does not decide. */
static void test_second_old_status_read_does_not_change_the_loss(void)
{
    static const uint32_t draws[] = {0U, 0U, 1U};
    static const struct flash_event expected[] = {
        {FSIM_TRACE_OPERATION_READ, 0x10U, 24U},   {FSIM_TRACE_OPERATION_READ, 0x10U, 24U},
        {FSIM_TRACE_OPERATION_READ, 0x10U, 24U},   {FSIM_TRACE_OPERATION_PROGRAM, 0x10U, 1U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x01U, 1U},
    };
    struct cut_image image = {0};
    struct event_log log = {.watched_address = 0x10U};

    cut_update(&old_status_cut, &image);

    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_KEY_ABSENT, recover(&image, draws, 3U, &log));
    assert_events(expected, sizeof(expected) / sizeof(expected[0]), &log);
}

/* The other recorded cut stops the one-bit WRITE program of the new record's status (PRE_WRITE 0x7F
 * to WRITE 0x3F) after the old record reached PRE_DELETE 0x1F, which reads without a draw. */
static void test_cut_of_the_write_program_leaves_the_new_status_unstable(void)
{
    static const uint32_t zero[] = {0U};
    static const uint32_t one[] = {1U};
    struct cut_image image = {0};

    cut_update(&new_status_cut, &image);

    TEST_ASSERT_EQUAL_HEX8(0x1FU, read_byte(&image, 0x10U, NULL, 0U));
    TEST_ASSERT_EQUAL_HEX8(0x3FU, read_byte(&image, 0x40U, zero, 1U));
    TEST_ASSERT_EQUAL_HEX8(0x7FU, read_byte(&image, 0x40U, one, 1U));
    fsim_device_destroy(image.device);
}

/* With the recorded draws, the recovery of the old record reads the new status as WRITE and
 * deletes the old record; the next step of the mount reads the same status as PRE_WRITE and marks
 * the new record as a header error. Both copies of the key are gone. */
static void test_mount_deletes_both_records_on_two_reads_of_the_new_status(void)
{
    static const uint32_t draws[] = {1U, 1U, 0U, 0U, 1U, 1U, 0U, 1U, 0U, 0U};
    static const struct flash_event expected[] = {
        {FSIM_TRACE_OPERATION_READ, 0x40U, 32U},   {FSIM_TRACE_OPERATION_READ, 0x40U, 24U},
        {FSIM_TRACE_OPERATION_READ, 0x40U, 32U},   {FSIM_TRACE_OPERATION_READ, 0x40U, 24U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x10U, 1U}, {FSIM_TRACE_OPERATION_READ, 0x40U, 32U},
        {FSIM_TRACE_OPERATION_READ, 0x40U, 24U},   {FSIM_TRACE_OPERATION_PROGRAM, 0x40U, 1U},
    };
    struct cut_image image = {0};
    struct event_log log = {.watched_address = 0x40U};

    cut_update(&new_status_cut, &image);

    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_KEY_ABSENT, recover(&image, draws, 10U, &log));
    assert_events(expected, sizeof(expected) / sizeof(expected[0]), &log);
}

/* Changing only the fourth draw makes the recovery read the new status as PRE_WRITE: the old
 * record is copied to 0x70 before its deletion, and the old value survives. */
static void test_fourth_new_status_read_decides_whether_the_old_record_is_copied(void)
{
    static const uint32_t draws[] = {1U, 1U, 0U, 1U, 1U, 1U};
    static const struct flash_event expected[] = {
        {FSIM_TRACE_OPERATION_READ, 0x40U, 32U},    {FSIM_TRACE_OPERATION_READ, 0x40U, 24U},
        {FSIM_TRACE_OPERATION_READ, 0x40U, 32U},    {FSIM_TRACE_OPERATION_READ, 0x40U, 24U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x70U, 1U},  {FSIM_TRACE_OPERATION_PROGRAM, 0x74U, 32U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x94U, 12U}, {FSIM_TRACE_OPERATION_PROGRAM, 0x70U, 1U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x10U, 1U},  {FSIM_TRACE_OPERATION_READ, 0x40U, 32U},
        {FSIM_TRACE_OPERATION_READ, 0x40U, 24U},    {FSIM_TRACE_OPERATION_PROGRAM, 0x40U, 1U},
    };
    struct cut_image image = {0};
    struct event_log log = {.watched_address = 0x40U};

    cut_update(&new_status_cut, &image);

    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_OLD_VALUE, recover(&image, draws, 6U, &log));
    assert_events(expected, sizeof(expected) / sizeof(expected[0]), &log);
}

/* Changing only the sixth draw makes the later step read the new status as WRITE: the new record
 * is kept, and the new value is read. */
static void test_sixth_new_status_read_decides_whether_the_new_record_survives(void)
{
    static const uint32_t draws[] = {1U, 1U, 0U, 0U, 1U, 0U};
    static const struct flash_event expected[] = {
        {FSIM_TRACE_OPERATION_READ, 0x40U, 32U},   {FSIM_TRACE_OPERATION_READ, 0x40U, 24U},
        {FSIM_TRACE_OPERATION_READ, 0x40U, 32U},   {FSIM_TRACE_OPERATION_READ, 0x40U, 24U},
        {FSIM_TRACE_OPERATION_PROGRAM, 0x10U, 1U}, {FSIM_TRACE_OPERATION_READ, 0x40U, 32U},
        {FSIM_TRACE_OPERATION_READ, 0x40U, 24U},
    };
    struct cut_image image = {0};
    struct event_log log = {.watched_address = 0x40U};

    cut_update(&new_status_cut, &image);

    TEST_ASSERT_EQUAL_INT(RECOVERY_OUTCOME_NEW_VALUE, recover(&image, draws, 6U, &log));
    assert_events(expected, sizeof(expected) / sizeof(expected[0]), &log);
}

/* Replays the recorded case with every draw after the cut fixed to `fixed`, so the unstable bit
 * holds one value for the whole recovery, and checks that the recovered state is complete. */
static void assert_fixed_status_bit_recovers_a_complete_state(const struct recorded_cut *cut,
                                                              uint32_t fixed)
{
    static uint32_t draws[DRAW_COUNT];
    const struct scan_config config = {.flash_geometry = geometry,
                                       .workload_seed = cut->workload_seed};
    struct scan_replay_result result = {0};

    draws[0] = cut_draws[0];
    draws[1] = cut_draws[1];
    for (size_t index = 2U; index < DRAW_COUNT; ++index) {
        draws[index] = fixed;
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(flashdb_scan_target(), &config, SCAN_FAULT_TORN_PROGRAM,
                                           cut->cut_operation_index, draws, DRAW_COUNT, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_NULL(result.violation_rule);
}

/* A status bit that keeps one value through the whole recovery, as in a model without per-read
 * instability, never loses the key in either recorded case. */
static void test_a_status_bit_fixed_for_the_whole_recovery_gives_a_complete_state(void)
{
    assert_fixed_status_bit_recovers_a_complete_state(&old_status_cut, 0U);
    assert_fixed_status_bit_recovers_a_complete_state(&old_status_cut, 1U);
    assert_fixed_status_bit_recovers_a_complete_state(&new_status_cut, 0U);
    assert_fixed_status_bit_recovers_a_complete_state(&new_status_cut, 1U);
}

/* Checks the status byte at the cut with draw 0 and with draw 1 of its one unstable bit: the two
 * values are the expected ones, and they differ exactly in the unstable mask. */
static void assert_status_byte_at_cut(const struct recorded_cut *cut, size_t address,
                                      uint8_t zero_value, uint8_t one_value, uint8_t unstable_mask)
{
    static const uint32_t zero[] = {0U};
    static const uint32_t one[] = {1U};
    struct cut_image image = {0};

    cut_update(cut, &image);
    TEST_ASSERT_EQUAL_HEX8(zero_value, read_byte(&image, address, zero, 1U));
    TEST_ASSERT_EQUAL_HEX8(one_value, read_byte(&image, address, one, 1U));
    TEST_ASSERT_EQUAL_HEX8(unstable_mask, (uint8_t)(zero_value ^ one_value));
    fsim_device_destroy(image.device);
}

/* Replays a recorded torn program with the given choices, and checks that the cut happened, the
 * replay did not run out of choices, and the two cold mounts recovered different states. */
static void assert_recorded_cut_mounts_diverge(const struct recorded_cut *cut,
                                               const uint32_t *choices, size_t choice_count)
{
    const struct scan_config config = {.flash_geometry = geometry,
                                       .workload_seed = cut->workload_seed};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_replay_case(flashdb_scan_target(), &config, SCAN_FAULT_TORN_PROGRAM,
                                         cut->cut_operation_index, choices, choice_count, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_STRING("mount_divergence", result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("second cold mount differs from the first", result.details);
}

/* Replays a recorded torn program with the given choices, and checks that the cut happened, the
 * replay did not run out of choices, and no rule is violated. */
static void assert_changed_choice_reports_no_violation(const struct recorded_cut *cut,
                                                       const uint32_t *choices, size_t choice_count)
{
    const struct scan_config config = {.flash_geometry = geometry,
                                       .workload_seed = cut->workload_seed};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_replay_case(flashdb_scan_target(), &config, SCAN_FAULT_TORN_PROGRAM,
                                         cut->cut_operation_index, choices, choice_count, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_NULL(result.violation_rule);
}

/* The cut stops the WRITE program of the status byte at 0x40 (PRE_WRITE 0x7F to WRITE 0x3F): draw 0
 * reads WRITE and draw 1 reads PRE_WRITE, so bit 6 is the only unstable bit of the byte. */
static void test_write_status_cut_leaves_bit_six_of_its_status_byte_unstable(void)
{
    assert_status_byte_at_cut(&write_status_cut, 0x40U, 0x3FU, 0x7FU, 0x40U);
}

/* With the recorded choices the two cold mounts recover different states: the first mount takes the
 * WRITE read of bit 6, and the second takes the other read. */
static void test_write_status_cut_mounts_diverge_with_the_recorded_choices(void)
{
    static const uint32_t choices[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U};

    assert_recorded_cut_mounts_diverge(&write_status_cut, choices,
                                       sizeof(choices) / sizeof(choices[0]));
}

/* Changing only the second choice from 2 to 1 removes the divergence: the replay reports no
 * violation. */
static void test_write_status_cut_with_second_choice_one_reports_no_violation(void)
{
    static const uint32_t choices[] = {0U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U};

    assert_changed_choice_reports_no_violation(&write_status_cut, choices,
                                               sizeof(choices) / sizeof(choices[0]));
}

/* The cut stops the PRE_DELETE program of the status byte at 0x10 (WRITE 0x3F to PRE_DELETE 0x1F):
 * draw 0 reads PRE_DELETE and draw 1 reads WRITE, so bit 5 is the only unstable bit of the byte. */
static void test_pre_delete_status_cut_leaves_bit_five_of_its_status_byte_unstable(void)
{
    assert_status_byte_at_cut(&pre_delete_status_cut, 0x10U, 0x1FU, 0x3FU, 0x20U);
}

/* With the recorded choices the two cold mounts recover different states: the first mount takes the
 * PRE_DELETE read of bit 5, and the second takes the other read. */
static void test_pre_delete_status_cut_mounts_diverge_with_the_recorded_choices(void)
{
    static const uint32_t choices[] = {0U, 2U, 1U, 0U, 0U, 0U, 0U, 1U, 0U};

    assert_recorded_cut_mounts_diverge(&pre_delete_status_cut, choices,
                                       sizeof(choices) / sizeof(choices[0]));
}

/* Changing only the second choice from 2 to 1 removes the divergence: the replay reports no
 * violation. */
static void test_pre_delete_status_cut_with_second_choice_one_reports_no_violation(void)
{
    static const uint32_t choices[] = {0U, 1U, 1U, 0U, 0U, 0U, 0U, 1U, 0U};

    assert_changed_choice_reports_no_violation(&pre_delete_status_cut, choices,
                                               sizeof(choices) / sizeof(choices[0]));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cut_of_the_pre_delete_program_leaves_the_old_status_unstable);
    RUN_TEST(test_mount_deletes_the_old_record_when_a_later_read_sees_write);
    RUN_TEST(test_third_old_status_read_decides_between_a_copy_and_a_loss);
    RUN_TEST(test_second_old_status_read_does_not_change_the_loss);
    RUN_TEST(test_cut_of_the_write_program_leaves_the_new_status_unstable);
    RUN_TEST(test_mount_deletes_both_records_on_two_reads_of_the_new_status);
    RUN_TEST(test_fourth_new_status_read_decides_whether_the_old_record_is_copied);
    RUN_TEST(test_sixth_new_status_read_decides_whether_the_new_record_survives);
    RUN_TEST(test_a_status_bit_fixed_for_the_whole_recovery_gives_a_complete_state);
    RUN_TEST(test_write_status_cut_leaves_bit_six_of_its_status_byte_unstable);
    RUN_TEST(test_write_status_cut_mounts_diverge_with_the_recorded_choices);
    RUN_TEST(test_write_status_cut_with_second_choice_one_reports_no_violation);
    RUN_TEST(test_pre_delete_status_cut_leaves_bit_five_of_its_status_byte_unstable);
    RUN_TEST(test_pre_delete_status_cut_mounts_diverge_with_the_recorded_choices);
    RUN_TEST(test_pre_delete_status_cut_with_second_choice_one_reports_no_violation);
    return UNITY_END();
}
