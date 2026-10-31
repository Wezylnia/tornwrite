/* The endurance measure: the events of a run, its stops and its totals, on flashkv and on a wrapper
 * of flashkv whose answers the tests script. The scripted answers make every expected index and
 * count a derivation from the script; the streams of the tests that read their keys come from
 * wl_generate_mixed, and the operations that they hold come from an independent reference of that
 * generator.
 *
 * Statuses that no test returns: NO_MEMORY, an allocation failure in the host; DEVICE_ERROR, a
 * failure of the harness' own calls to the device; and COUNTER_OVERFLOW. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <comparison/endurance.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/board.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <unity.h>
#include <workload/workload.h>

#define SECTOR_COUNT    16U
#define PAYLOAD_PER_PUT ((uint64_t)WL_KEY_BYTES + (uint64_t)WL_VALUE_BYTES)
#define FLASHKV_KEYS    32U

static const struct wl_mix comparison_mix = {{1U, 1U, 1U, 0U, 0U, 0U, 0U, 0U, 0U}};
static const struct wl_mix reads_and_puts_mix = {{2U, 3U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
static const struct wl_mix puts_mix = {{0U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};

enum defect {
    DEFECT_NONE = 0,
    DEFECT_PUTS_FAIL_FROM_THE_FIFTH,
    DEFECT_PUTS_FAIL_EXCEPT_EVERY_EIGHTH,
    DEFECT_PUT_LIES,
    DEFECT_PUTS_REFUSED_FROM_THE_FIFTH,
    DEFECT_SECOND_GET_FAILS,
    DEFECT_SECOND_DELETE_DENIES,
    DEFECT_SECOND_MOUNT_FAILS
};

static enum defect test_defect;
static unsigned put_calls;
static unsigned get_calls;
static unsigned delete_calls;
static unsigned mount_calls;
/* The number of the put that DEFECT_PUT_LIES acknowledges and does not write. */
static unsigned lying_put_number;
static unsigned operation_calls;
static struct fsim_device *wrapped_device;
/* What the observer of the failed-flash test saw. */
static unsigned observed_operations;
static uint64_t observed_failures;
static bool failure_seen;
static uint64_t failure_operation_index;
static uint64_t failure_erase_counts[SECTOR_COUNT];

void setUp(void)
{
    test_defect = DEFECT_NONE;
    put_calls = 0U;
    get_calls = 0U;
    delete_calls = 0U;
    mount_calls = 0U;
    operation_calls = 0U;
    wrapped_device = NULL;
    observed_operations = 0U;
    observed_failures = 0U;
    failure_seen = false;
    failure_operation_index = 0U;
}

void tearDown(void)
{
}

static struct kv_store real_store(void *adapter)
{
    return flashkv_scan_target()->as_store(adapter);
}

/* Records the first operation in which the device failed a flash operation, with the erase counts
 * of the sectors when that operation ended. */
static void note_failure_at_the_end_of_an_operation(void)
{
    if (observed_failures > 0U && !failure_seen) {
        failure_seen = true;
        failure_operation_index = operation_calls - 1U;
        for (size_t sector = 0U; sector < SECTOR_COUNT; ++sector) {
            TEST_ASSERT_EQUAL(FSIM_STATUS_OK, fsim_get_erase_count(wrapped_device, sector,
                                                                   &failure_erase_counts[sector]));
        }
    }
}

static enum kv_status wrapped_put(void *context, const uint8_t *key, size_t key_length,
                                  const uint8_t *value, size_t value_length)
{
    enum kv_status status = KV_STATUS_OK;

    ++put_calls;
    ++operation_calls;
    if ((test_defect == DEFECT_PUTS_FAIL_FROM_THE_FIFTH && put_calls >= 5U) ||
        (test_defect == DEFECT_PUTS_FAIL_EXCEPT_EVERY_EIGHTH && put_calls >= 5U &&
         put_calls % 8U != 0U)) {
        status = KV_STATUS_IO_ERROR;
    } else if (test_defect == DEFECT_PUTS_REFUSED_FROM_THE_FIFTH && put_calls >= 5U) {
        status = KV_STATUS_NO_SPACE;
    } else if (test_defect != DEFECT_PUT_LIES || put_calls != lying_put_number) {
        status = real_store(context).put(context, key, key_length, value, value_length);
    }
    note_failure_at_the_end_of_an_operation();
    return status;
}

static enum kv_status wrapped_get(void *context, const uint8_t *key, size_t key_length,
                                  uint8_t *value, size_t value_capacity, size_t *value_length)
{
    ++get_calls;
    ++operation_calls;
    const enum kv_status status = test_defect == DEFECT_SECOND_GET_FAILS && get_calls == 2U
                                      ? KV_STATUS_IO_ERROR
                                      : real_store(context).get(context, key, key_length, value,
                                                                value_capacity, value_length);

    note_failure_at_the_end_of_an_operation();
    return status;
}

/* The second delete answers NOT_FOUND and removes nothing. */
static enum kv_status wrapped_remove(void *context, const uint8_t *key, size_t key_length)
{
    ++delete_calls;
    ++operation_calls;
    const enum kv_status status = test_defect == DEFECT_SECOND_DELETE_DENIES && delete_calls == 2U
                                      ? KV_STATUS_NOT_FOUND
                                      : real_store(context).remove(context, key, key_length);

    note_failure_at_the_end_of_an_operation();
    return status;
}

static enum scan_status wrapped_create(struct fsim_device *device, void **adapter_out)
{
    wrapped_device = device;
    return flashkv_scan_target()->create(device, adapter_out);
}

static enum scan_status wrapped_mount(void *adapter)
{
    ++mount_calls;
    if (test_defect == DEFECT_SECOND_MOUNT_FAILS && mount_calls == 2U) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return flashkv_scan_target()->mount(adapter);
}

static bool wrapped_supports_geometry(const struct fsim_geometry *geometry)
{
    return flashkv_scan_target()->supports_geometry(geometry);
}

static void wrapped_destroy(void *adapter)
{
    flashkv_scan_target()->destroy(adapter);
}

static enum scan_status wrapped_format_and_mount(void *adapter)
{
    return flashkv_scan_target()->format_and_mount(adapter);
}

static struct kv_store wrapped_as_store(void *adapter)
{
    struct kv_store store = real_store(adapter);

    store.put = wrapped_put;
    store.get = wrapped_get;
    store.remove = wrapped_remove;
    return store;
}

static const struct scan_target wrapped_target = {.name = "flashkv-wrapped",
                                                  .supports_geometry = wrapped_supports_geometry,
                                                  .create = wrapped_create,
                                                  .destroy = wrapped_destroy,
                                                  .format_and_mount = wrapped_format_and_mount,
                                                  .mount = wrapped_mount,
                                                  .as_store = wrapped_as_store};

/* The standard flash of the comparison with `keys` keys, `operations` operations, a restart after
 * every `restart_interval` operations and `endurance_erases` erases per sector. */
static struct comparison_config make_config(uint64_t seed, uint32_t keys, uint32_t operations,
                                            uint32_t restart_interval, uint64_t endurance_erases)
{
    const struct fsim_board *board = fsim_board_find("esp32-spi-nor");
    struct comparison_config config = {.geometry = {.sector_size_bytes = 4096U,
                                                    .sector_count = SECTOR_COUNT,
                                                    .read_unit_bytes = 1U,
                                                    .program_unit_bytes = 1U},
                                       .profile = fsim_profile_generic_nor,
                                       .timing = board->timing,
                                       .workload_seed = seed,
                                       .key_count = keys,
                                       .operation_count = operations,
                                       .restart_interval = restart_interval};

    config.profile.endurance_erases = endurance_erases;
    return config;
}

static struct comparison_library wrapped_library(void)
{
    return (struct comparison_library){.target = &wrapped_target, .key_limit = 0U};
}

static void expect_event(const struct comparison_endurance *endurance,
                         enum comparison_endurance_event_kind kind, uint64_t operation_index,
                         uint64_t payload_bytes)
{
    const struct comparison_endurance_event *event = &endurance->events[kind];

    TEST_ASSERT_TRUE_MESSAGE(event->reached, "the event happened");
    TEST_ASSERT_EQUAL_UINT64(operation_index, event->operation_index);
    TEST_ASSERT_EQUAL_UINT64(payload_bytes, event->payload_bytes);
}

static void expect_no_event(const struct comparison_endurance *endurance,
                            enum comparison_endurance_event_kind kind)
{
    TEST_ASSERT_FALSE_MESSAGE(endurance->events[kind].reached, "the event did not happen");
    TEST_ASSERT_EQUAL_UINT64(0U, endurance->events[kind].operation_index);
    TEST_ASSERT_EQUAL_UINT64(0U, endurance->events[kind].payload_bytes);
}

/* Without wear, a library that answers every operation reaches the cap: only the stop happened, at
 * the last operation, with the payload of the 17 puts of the stream of seed 7 over 4 keys, which a
 * reference of wl_generate_mixed gives. */
static void test_a_run_without_wear_stops_at_the_cap_with_only_the_stop_event(void)
{
    const struct comparison_config config = make_config(7U, 4U, 40U, 10U, 1000U);
    const struct comparison_library library = {.target = flashkv_scan_target(),
                                               .key_limit = FLASHKV_KEYS};
    struct comparison_endurance endurance;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &comparison_mix, &library, &endurance));
    TEST_ASSERT_EQUAL_UINT64(SECTOR_COUNT, endurance.sector_count);
    TEST_ASSERT_EQUAL_UINT64(1000U, endurance.endurance_erases);
    TEST_ASSERT_EQUAL_UINT64(40U, endurance.operation_cap);
    TEST_ASSERT_EQUAL_UINT64(40U, endurance.operations_run);
    TEST_ASSERT_EQUAL_INT(COMPARISON_ENDURANCE_STOP_OPERATION_CAP, endurance.stop_reason);
    TEST_ASSERT_EQUAL_UINT64(0U, endurance.failed_flash_operation_count);
    TEST_ASSERT_EQUAL_UINT64(0U, endurance.refused_put_count);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT);
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_STOP, 39U, 17U * PAYLOAD_PER_PUT);
    comparison_endurance_destroy(&endurance);
}

/* The stop event holds the erase count of every sector at the end of the run. Formatting erases
 * each of the 16 sectors once. The first put erases sector 0, the first flash operation after
 * formatting, as the operation trace of a long flashkv run shows, and each cold restart opens the
 * log in the next sector by erasing it. With no restart the counts are 2 for sector 0 and 1 for the
 * rest; with the 3 restarts of a restart interval of 10 over 40 operations, after operations 9, 19
 * and 29, sectors 0 to 3 have 2. */
static void test_the_stop_event_holds_the_erase_count_of_every_sector(void)
{
    static const uint64_t without_restarts[SECTOR_COUNT] = {2U, 1U, 1U, 1U, 1U, 1U, 1U, 1U,
                                                            1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    static const uint64_t with_three_restarts[SECTOR_COUNT] = {2U, 2U, 2U, 2U, 1U, 1U, 1U, 1U,
                                                               1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    const struct comparison_library library = {.target = flashkv_scan_target(),
                                               .key_limit = FLASHKV_KEYS};
    const struct comparison_config plain = make_config(7U, 4U, 40U, 0U, 0U);
    const struct comparison_config restarted = make_config(7U, 4U, 40U, 10U, 0U);
    struct comparison_endurance endurance;
    const size_t stop_row = (size_t)COMPARISON_ENDURANCE_EVENT_STOP * SECTOR_COUNT;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&plain, &comparison_mix, &library, &endurance));
    TEST_ASSERT_EQUAL_UINT64_ARRAY(without_restarts, &endurance.event_erase_counts[stop_row],
                                   SECTOR_COUNT);
    comparison_endurance_destroy(&endurance);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_endurance(
                                                &restarted, &comparison_mix, &library, &endurance));
    TEST_ASSERT_EQUAL_UINT64_ARRAY(with_three_restarts, &endurance.event_erase_counts[stop_row],
                                   SECTOR_COUNT);
    comparison_endurance_destroy(&endurance);
}

/* The puts from the fifth on answer an I/O error and write nothing. The fifth put, operation 4, is
 * the first user-visible error, after 4 puts of payload. Each put fails, so the eighth consecutive
 * failure is operation 11: the stop is unusable, 12 operations ran, and the payload is that of the
 * 4 puts that succeeded. No read happens, so no answer contradicts the model of the keys. */
static void test_eight_consecutive_io_errors_make_the_library_unusable(void)
{
    const struct comparison_config config = make_config(3U, 4U, 30U, 0U, 0U);
    const struct comparison_library library = wrapped_library();
    struct comparison_endurance endurance;

    test_defect = DEFECT_PUTS_FAIL_FROM_THE_FIFTH;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &puts_mix, &library, &endurance));
    TEST_ASSERT_EQUAL_UINT64(12U, endurance.operations_run);
    TEST_ASSERT_EQUAL_INT(COMPARISON_ENDURANCE_STOP_UNUSABLE, endurance.stop_reason);
    TEST_ASSERT_EQUAL_UINT64(0U, endurance.refused_put_count);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION);
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR, 4U,
                 4U * PAYLOAD_PER_PUT);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT);
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_STOP, 11U, 4U * PAYLOAD_PER_PUT);
    comparison_endurance_destroy(&endurance);
}

/* Every put from the fifth on answers an I/O error except each eighth, so no 8 errors follow one
 * another: the longest run of errors is 7, puts 9 to 15. The library is never unusable and the run
 * reaches its 30 operations; the first error is still operation 4. The puts that succeed are the
 * first 4 and the 8th, 16th and 24th: 7 puts of payload. */
static void test_errors_separated_by_a_success_never_make_the_library_unusable(void)
{
    const struct comparison_config config = make_config(3U, 4U, 30U, 0U, 0U);
    const struct comparison_library library = wrapped_library();
    struct comparison_endurance endurance;

    test_defect = DEFECT_PUTS_FAIL_EXCEPT_EVERY_EIGHTH;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &puts_mix, &library, &endurance));
    TEST_ASSERT_EQUAL_UINT64(30U, endurance.operations_run);
    TEST_ASSERT_EQUAL_INT(COMPARISON_ENDURANCE_STOP_OPERATION_CAP, endurance.stop_reason);
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR, 4U,
                 4U * PAYLOAD_PER_PUT);
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_STOP, 29U, 7U * PAYLOAD_PER_PUT);
    comparison_endurance_destroy(&endurance);
}

/* The third put answers OK and writes nothing. In the stream of seed 16 over 6 keys with 2 reads to
 * 3 puts, the puts are operations 0, 1, 5, 6, 7, 9, ...; the third, operation 5, is a put of key 3,
 * and the first later operation on key 3 is the read at operation 8, which finds the key absent
 * or with an older value. That read is the lost acknowledgement, after the 5 puts at operations 0,
 * 1, 5, 6 and 7, which all answered OK. The restart after operation 9 comes later. */
static void test_a_put_that_is_acknowledged_and_not_written_is_found_by_a_read(void)
{
    const struct comparison_config config = make_config(16U, 6U, 24U, 10U, 0U);
    const struct comparison_library library = wrapped_library();
    struct comparison_endurance endurance;

    test_defect = DEFECT_PUT_LIES;
    lying_put_number = 3U;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_OK,
        comparison_measure_endurance(&config, &reads_and_puts_mix, &library, &endurance));
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT, 8U,
                 5U * PAYLOAD_PER_PUT);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR);
    comparison_endurance_destroy(&endurance);
}

/* The restart after operation 19, the second restart, does not mount: the stop is operation 19 with
 * the payload of 20 puts, and 20 operations ran. */
static void test_a_restart_that_does_not_mount_stops_the_run(void)
{
    const struct comparison_config config = make_config(5U, 4U, 40U, 10U, 0U);
    const struct comparison_library library = wrapped_library();
    struct comparison_endurance endurance;

    test_defect = DEFECT_SECOND_MOUNT_FAILS;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &puts_mix, &library, &endurance));
    TEST_ASSERT_EQUAL_UINT64(20U, endurance.operations_run);
    TEST_ASSERT_EQUAL_INT(COMPARISON_ENDURANCE_STOP_MOUNT_FAILED, endurance.stop_reason);
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_STOP, 19U, 20U * PAYLOAD_PER_PUT);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR);
    comparison_endurance_destroy(&endurance);
}

/* A put that the library refuses for lack of space is neither an error nor a lost acknowledgement.
 * flashkv holds 32 keys, and the stream of seed 11 over 40 keys has 3 puts of a 33rd key or later
 * when 32 are live, which a simulation of the stream gives: 97 puts succeed. */
static void test_puts_refused_for_lack_of_space_are_counted_and_are_not_errors(void)
{
    const struct comparison_config config = make_config(11U, 40U, 100U, 0U, 0U);
    const struct comparison_library library = {.target = flashkv_scan_target(),
                                               .key_limit = FLASHKV_KEYS};
    struct comparison_endurance endurance;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &puts_mix, &library, &endurance));
    TEST_ASSERT_EQUAL_UINT64(3U, endurance.refused_put_count);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT);
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_STOP, 99U, 97U * PAYLOAD_PER_PUT);
    comparison_endurance_destroy(&endurance);
}

/* The sixth put, operation 5 of the puts-only stream of seed 2 over 4 keys, is acknowledged and not
 * written. It is a put of key 3, the last key, whose earlier puts at operations 2 and 3 were
 * written, and operations 6 to 9 touch other keys, so nothing reads key 3 before the restart after
 * operation 9. The read of every key after that restart finds the older value of key 3, a lost
 * acknowledgement at operation 9 after the 10 puts of operations 0 to 9. */
static void test_a_put_that_is_acknowledged_and_not_written_is_found_after_a_restart(void)
{
    const struct comparison_config config = make_config(2U, 4U, 30U, 10U, 0U);
    const struct comparison_library library = wrapped_library();
    struct comparison_endurance endurance;

    test_defect = DEFECT_PUT_LIES;
    lying_put_number = 6U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &puts_mix, &library, &endurance));
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT, 9U,
                 10U * PAYLOAD_PER_PUT);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR);
    comparison_endurance_destroy(&endurance);
}

/* In the stream of seed 4 over 6 keys with 1 read to 3 puts to 2 deletes, operations 0 to 2 put
 * keys 4, 0 and 5, operation 3 deletes key 0 and operation 4 deletes key 5. The second delete
 * answers NOT_FOUND and removes nothing: key 5 was put and acknowledged, so that answer is the lost
 * acknowledgement at operation 4 after 3 puts, and NOT_FOUND for a delete is not an error. */
static void test_a_delete_that_denies_a_key_that_was_acknowledged_is_a_lost_acknowledgement(void)
{
    static const struct wl_mix reads_puts_and_deletes_mix = {{1U, 3U, 2U, 0U, 0U, 0U, 0U, 0U, 0U}};
    const struct comparison_config config = make_config(4U, 6U, 30U, 0U, 0U);
    const struct comparison_library library = wrapped_library();
    struct comparison_endurance endurance;

    test_defect = DEFECT_SECOND_DELETE_DENIES;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_OK,
        comparison_measure_endurance(&config, &reads_puts_and_deletes_mix, &library, &endurance));
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT, 4U,
                 3U * PAYLOAD_PER_PUT);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR);
    comparison_endurance_destroy(&endurance);
}

/* In the stream of seed 16 over 6 keys, the reads are operations 2, 3, 4 and 8 on. The second read,
 * operation 3, answers an I/O error after the 2 puts of operations 0 and 1: it is the first
 * user-visible error, it says nothing about the key, and one error is not 8 in a row. */
static void test_a_read_answered_with_an_error_is_an_error_and_not_a_lost_acknowledgement(void)
{
    const struct comparison_config config = make_config(16U, 6U, 24U, 0U, 0U);
    const struct comparison_library library = wrapped_library();
    struct comparison_endurance endurance;

    test_defect = DEFECT_SECOND_GET_FAILS;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_OK,
        comparison_measure_endurance(&config, &reads_and_puts_mix, &library, &endurance));
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR, 3U,
                 2U * PAYLOAD_PER_PUT);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT);
    TEST_ASSERT_EQUAL_INT(COMPARISON_ENDURANCE_STOP_OPERATION_CAP, endurance.stop_reason);
    comparison_endurance_destroy(&endurance);
}

/* In the puts-only stream of seed 2 over 4 keys with a restart after every 10 operations, no get
 * runs before the read of every key after the restart that follows operation 9. The second of those
 * reads answers an I/O error: it is the first user-visible error, at operation 9 after the 10 puts
 * of operations 0 to 9, and the reads of the keys after it show no lost acknowledgement. */
static void test_a_read_after_a_restart_answered_with_an_error_is_the_first_error(void)
{
    const struct comparison_config config = make_config(2U, 4U, 30U, 10U, 0U);
    const struct comparison_library library = wrapped_library();
    struct comparison_endurance endurance;

    test_defect = DEFECT_SECOND_GET_FAILS;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &puts_mix, &library, &endurance));
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR, 9U,
                 10U * PAYLOAD_PER_PUT);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION);
    TEST_ASSERT_EQUAL_UINT64(30U, endurance.operations_run);
    TEST_ASSERT_EQUAL_INT(COMPARISON_ENDURANCE_STOP_OPERATION_CAP, endurance.stop_reason);
    comparison_endurance_destroy(&endurance);
}

/* Every put from the fifth on is refused for lack of space: 26 of the 30 puts are refused, none is
 * an error, and 26 refusals in a row do not make the library unusable. */
static void test_refusals_for_lack_of_space_never_make_the_library_unusable(void)
{
    const struct comparison_config config = make_config(3U, 4U, 30U, 0U, 0U);
    const struct comparison_library library = wrapped_library();
    struct comparison_endurance endurance;

    test_defect = DEFECT_PUTS_REFUSED_FROM_THE_FIFTH;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &puts_mix, &library, &endurance));
    TEST_ASSERT_EQUAL_UINT64(26U, endurance.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(30U, endurance.operations_run);
    TEST_ASSERT_EQUAL_INT(COMPARISON_ENDURANCE_STOP_OPERATION_CAP, endurance.stop_reason);
    expect_no_event(&endurance, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR);
    expect_event(&endurance, COMPARISON_ENDURANCE_EVENT_STOP, 29U, 4U * PAYLOAD_PER_PUT);
    comparison_endurance_destroy(&endurance);
}

static void record_operation(void *context, uint64_t operation_index,
                             enum fsim_trace_operation operation, uint64_t address_bytes,
                             uint64_t length_bytes, enum fsim_status status)
{
    (void)context;
    (void)operation_index;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
    ++observed_operations;
    observed_failures += status == FSIM_STATUS_OPERATION_FAILED ? 1U : 0U;
}

/* Checks the erase counts of the events of the wear run: those that the wrapper noted when the
 * first failure ended its operation, and the literal counts after operations 0 and 1 that the
 * trace gives. */
static void expect_wear_run_erase_counts(const struct comparison_endurance *first)
{
    static const uint64_t counts_after_operation_0[SECTOR_COUNT] = {2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U,
                                                                    1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    static const uint64_t counts_after_operation_1[SECTOR_COUNT] = {2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U,
                                                                    2U, 2U, 2U, 2U, 2U, 2U, 1U, 1U};

    TEST_ASSERT_EQUAL_UINT64_ARRAY(
        failure_erase_counts,
        &first->event_erase_counts[(size_t)COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION *
                                   SECTOR_COUNT],
        SECTOR_COUNT);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(
        counts_after_operation_0,
        &first->event_erase_counts[(size_t)COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION *
                                   SECTOR_COUNT],
        SECTOR_COUNT);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(
        counts_after_operation_1,
        &first->event_erase_counts[(size_t)COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR *
                                   SECTOR_COUNT],
        SECTOR_COUNT);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(
        counts_after_operation_1,
        &first->event_erase_counts[(size_t)COMPARISON_ENDURANCE_EVENT_STOP * SECTOR_COUNT],
        SECTOR_COUNT);
}

/* Checks that a second run from the same seed gives the measure of the first. */
static void expect_same_measure(const struct comparison_endurance *first,
                                const struct comparison_endurance *second)
{
    TEST_ASSERT_EQUAL_UINT64(first->operations_run, second->operations_run);
    TEST_ASSERT_EQUAL_INT(first->stop_reason, second->stop_reason);
    TEST_ASSERT_EQUAL_UINT64(first->failed_flash_operation_count,
                             second->failed_flash_operation_count);
    TEST_ASSERT_EQUAL_MEMORY(first->events, second->events, sizeof(first->events));
    TEST_ASSERT_EQUAL_UINT64_ARRAY(first->event_erase_counts, second->event_erase_counts,
                                   (size_t)COMPARISON_ENDURANCE_EVENT_COUNT * SECTOR_COUNT);
}

/* With an endurance of 2 erases a sector is worn from the second erase, which the first put of a
 * flashkv run reaches in a sector that formatting erased. The device then fails programs by the
 * end-of-life choice of the seeded driver. The trace of the run, seed 2 over 4 keys, gives the
 * values below:
 * - Formatting is 14 header reads, the erase of each of the 16 sectors once, and the write and the
 *   read of the anchor.
 * - Operation 0, the first put, erases data sector 0, its second erase, and the program that
 *   follows fails: that is the first failed flash operation. The library abandons each sector
 *   whose program fails and moves to the next, so operation 0 passes through data sectors 0 to 6
 *   with 7 failed programs and is acknowledged in sector 7, the 8 sectors at 2 erases.
 * - Operation 1, the put that follows, fails in sector 7 and in sectors 8 to 13, 7 failed
 *   programs, so 14 in all, one in each of the 14 data sectors (16 sectors, 2 of them anchors). No
 *   data sector is left: the put answers with an I/O error, the first user-visible error, and
 *   every data sector is at 2 erases.
 * - The library is then closed, so operations 2 to 8 answer with an I/O error without a flash
 *   operation. Operations 1 to 8 are the 8 consecutive errors that make the library unusable: the
 *   run stops after operation 8, 9 operations in all.
 * The observer of the library, called through the measure's own, counts the failures, and the
 * wrapper notes the operation in which the first one happened and the erase counts when that
 * operation ended; each equals the measure's. The payload is that of the one acknowledged put. A
 * second run from the same seed gives the same measure. */
static void test_the_first_failed_flash_operation_is_found_with_the_erase_counts(void)
{
    const struct comparison_config config = make_config(2U, 4U, 200U, 0U, 2U);
    struct comparison_library library = wrapped_library();
    struct comparison_endurance first;
    struct comparison_endurance second;

    library.observer = record_operation;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &puts_mix, &library, &first));
    if (!failure_seen) {
        TEST_FAIL_MESSAGE("no flash operation failed");
    }
    TEST_ASSERT_EQUAL_UINT64(9U, first.operations_run);
    TEST_ASSERT_EQUAL_INT(COMPARISON_ENDURANCE_STOP_UNUSABLE, first.stop_reason);
    TEST_ASSERT_EQUAL_UINT64(14U, first.failed_flash_operation_count);
    TEST_ASSERT_EQUAL_UINT64(14U, observed_failures);
    expect_event(&first, COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION, 0U, PAYLOAD_PER_PUT);
    expect_event(&first, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR, 1U, PAYLOAD_PER_PUT);
    expect_no_event(&first, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT);
    expect_event(&first, COMPARISON_ENDURANCE_EVENT_STOP, 8U, PAYLOAD_PER_PUT);
    TEST_ASSERT_EQUAL_UINT64(
        failure_operation_index,
        first.events[COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION].operation_index);
    expect_wear_run_erase_counts(&first);
    setUp();
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &puts_mix, &library, &second));
    expect_same_measure(&first, &second);
    comparison_endurance_destroy(&second);
    comparison_endurance_destroy(&first);
}

/* The flash operations of the steps of one kind. */
static uint64_t operations_of_steps(const struct comparison_run *run,
                                    enum comparison_step_kind kind)
{
    uint64_t operations = 0U;

    for (size_t index = 0U; index < run->step_count; ++index) {
        if (run->steps[index].kind == kind) {
            operations += run->steps[index].work.operation_count;
        }
    }
    return operations;
}

/* Copies the flash operations of the first `capacity` restart steps. */
static void copy_restart_operations(const struct comparison_run *run, uint64_t *operations,
                                    size_t capacity)
{
    size_t found = 0U;

    for (size_t index = 0U; index < run->step_count && found < capacity; ++index) {
        if (run->steps[index].kind == COMPARISON_STEP_RESTART) {
            operations[found++] = run->steps[index].work.operation_count;
        }
    }
}

/* The library's observer receives every flash operation of the run, formatting included, as it
 * does in a measured run: the same configuration on the same library gives the same count, 2254
 * for seed 7 over 4 keys, 40 operations and a restart after every 10. The trace of the run gives
 * the count:
 * - Formatting is 32 operations: 14 header reads, 16 erases, and the write and the read of the
 *   anchor.
 * - The 12 gets take none: flashkv answers from its table in RAM.
 * - The first put takes 7 operations: the erase of sector 0, the programs of its header, of the
 *   commit of the empty snapshot and of an anchor slot, the read of that slot back, and the
 *   programs of the put record and of its commit. The 16 other puts take 2 programs each, a
 *   record and its commit, 32 in all, so the 17 puts take 39.
 * - Of the 11 deletes, 8 are of present keys and take 2 programs each, 16 in all; the 3 of absent
 *   keys, operations 1, 25 and 36, take none.
 * - The 3 restarts follow operations 9, 19 and 29: a restart is not due after the last operation.
 *   Each reads the 682 slots of the two anchor sectors (4096 bytes in slots of 12), the headers
 *   of 2 data sectors, and the 2R + 1 reads of the R records of the active sector, each a header
 *   and a payload, and of the end of its log. It then writes a snapshot: it erases a sector,
 *   programs the header, a record for each of its k live keys, the commit and an anchor slot, and
 *   reads the slot back. That is 690 + 2R + k operations. R is the put records and the commit
 *   of the snapshot that the sector begins with, plus 2 records for each of the puts and deletes
 *   of present keys since: R = 11 and k = 1 give 713, R = 16 and k = 3 give 725, and R = 18 and
 *   k = 3 give 729, 2167 in all.
 * Formatting 32, puts 39, deletes 16 and restarts 2167 are the 2254 operations of the observer
 * and, without formatting, the 2222 that the simulator counts for the steps. */
static void test_the_observer_of_the_library_sees_the_operations_of_the_run(void)
{
    static const uint64_t restart_operations[3] = {713U, 725U, 729U};
    uint64_t found_restart_operations[3] = {0U};

    const struct comparison_config config = make_config(7U, 4U, 40U, 10U, 0U);
    struct comparison_library library = {.target = flashkv_scan_target(),
                                         .key_limit = FLASHKV_KEYS};
    struct comparison_endurance endurance;
    struct comparison_run run;
    unsigned endurance_operations = 0U;

    library.observer = record_operation;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_endurance(&config, &comparison_mix, &library, &endurance));
    endurance_operations = observed_operations;
    setUp();
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
    TEST_ASSERT_EQUAL_UINT32(2254U, endurance_operations);
    TEST_ASSERT_EQUAL_UINT32(2254U, observed_operations);
    TEST_ASSERT_EQUAL_UINT64(2222U, run.total.operation_count);
    TEST_ASSERT_EQUAL_UINT64(3U, run.restart_count);
    TEST_ASSERT_EQUAL_UINT64(0U, operations_of_steps(&run, COMPARISON_STEP_GET));
    TEST_ASSERT_EQUAL_UINT64(39U, operations_of_steps(&run, COMPARISON_STEP_PUT));
    TEST_ASSERT_EQUAL_UINT64(16U, operations_of_steps(&run, COMPARISON_STEP_DELETE));
    TEST_ASSERT_EQUAL_UINT64(2167U, operations_of_steps(&run, COMPARISON_STEP_RESTART));
    copy_restart_operations(&run, found_restart_operations, 3U);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(restart_operations, found_restart_operations, 3U);
    comparison_run_destroy(&run);
    comparison_endurance_destroy(&endurance);
}

/* Every refusal: NULL pointers, a missing target, no keys, no operations, a mix with a weight on
 * the first kind beyond DELETE or on the last kind, a mix with no weight among GET, PUT and DELETE,
 * and a mix whose weights add up to more than a 32-bit number, which the generator refuses. */
static void test_invalid_arguments_are_refused(void)
{
    const struct comparison_config config = make_config(1U, 4U, 10U, 0U, 0U);
    const struct comparison_library library = {.target = flashkv_scan_target(), .key_limit = 0U};
    const struct comparison_library no_target = {.target = NULL, .key_limit = 0U};
    struct wl_mix beyond_delete = puts_mix;
    struct wl_mix beyond_delete_last_kind = puts_mix;
    const struct wl_mix no_weight = {{0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    const struct wl_mix overflowing_weights = {
        {UINT32_MAX, UINT32_MAX, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    struct comparison_config invalid = config;
    struct comparison_endurance endurance;

    beyond_delete.weights[WL_OPERATION_RESTART] = 1U;
    beyond_delete_last_kind.weights[WL_OPERATION_TRANSACTION_ABORT] = 1U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_endurance(NULL, &puts_mix, &library, &endurance));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_endurance(&config, NULL, &library, &endurance));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_endurance(&config, &puts_mix, NULL, &endurance));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_endurance(&config, &puts_mix, &no_target, &endurance));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_endurance(&config, &puts_mix, &library, NULL));
    invalid.key_count = 0U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_endurance(&invalid, &puts_mix, &library, &endurance));
    invalid = config;
    invalid.operation_count = 0U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_endurance(&invalid, &puts_mix, &library, &endurance));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_endurance(&config, &beyond_delete, &library, &endurance));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_measure_endurance(&config, &beyond_delete_last_kind, &library, &endurance));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_endurance(&config, &no_weight, &library, &endurance));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_measure_endurance(&config, &overflowing_weights, &library, &endurance));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_run_without_wear_stops_at_the_cap_with_only_the_stop_event);
    RUN_TEST(test_the_stop_event_holds_the_erase_count_of_every_sector);
    RUN_TEST(test_eight_consecutive_io_errors_make_the_library_unusable);
    RUN_TEST(test_errors_separated_by_a_success_never_make_the_library_unusable);
    RUN_TEST(test_a_put_that_is_acknowledged_and_not_written_is_found_by_a_read);
    RUN_TEST(test_a_put_that_is_acknowledged_and_not_written_is_found_after_a_restart);
    RUN_TEST(test_a_delete_that_denies_a_key_that_was_acknowledged_is_a_lost_acknowledgement);
    RUN_TEST(test_a_read_answered_with_an_error_is_an_error_and_not_a_lost_acknowledgement);
    RUN_TEST(test_a_read_after_a_restart_answered_with_an_error_is_the_first_error);
    RUN_TEST(test_refusals_for_lack_of_space_never_make_the_library_unusable);
    RUN_TEST(test_a_restart_that_does_not_mount_stops_the_run);
    RUN_TEST(test_puts_refused_for_lack_of_space_are_counted_and_are_not_errors);
    RUN_TEST(test_the_first_failed_flash_operation_is_found_with_the_erase_counts);
    RUN_TEST(test_the_observer_of_the_library_sees_the_operations_of_the_run);
    RUN_TEST(test_invalid_arguments_are_refused);
    return UNITY_END();
}
