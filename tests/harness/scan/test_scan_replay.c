#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <littlefs_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "stream_checks.h"

/* Statuses that no test returns: NO_MEMORY, which comes only from an allocation failure that the
 * tests reach through no hook. DEVICE_ERROR from the device statistics, from the library's format
 * and from the byte read of a range inside the device is not reached either, because the simulator
 * does not fail those calls for a valid case, and a range outside the device is refused first.
 */

static const struct scan_config replay_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

/* LittleFS in 8 sectors of 256 bytes with 16-byte read and program units: its update erases a
 * sector. */
static const struct scan_config erase_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

/* The same LittleFS layout and seed, with the pre-programming switch: the erases of its update
 * draw a phase first. */
static const struct scan_config pre_erase_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .erase_starts_with_pre_program = true,
    .workload_seed = UINT64_C(0x20261018),
};

/* Returns the whole output of the LittleFS campaign of `config` as a NUL-terminated string that the
 * caller frees. */
static char *campaign_output(const struct scan_config *config)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(littlefs_scan_target(), config, stream, &summary));
    /* The update of `erase_config` makes 188 flash operations, 3 of them programs and 1 an erase.
     * Its campaign writes one line for each of their 376 clean cuts, before and after each one, the
     * 3 torn programs, the torn erase, the weak-sector case and the nested case: 382 records. */
    TEST_ASSERT_EQUAL_UINT64(382U, summary.record_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    // cppcheck-suppress nullPointerOutOfResources
    const long size = ftell(stream);
    if (size <= 0L) {
        TEST_FAIL_MESSAGE("the campaign output is empty");
    }
    TEST_ASSERT_EQUAL_UINT64(382U, stream_count_lines(stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    char *text = malloc((size_t)size + 1U);
    TEST_ASSERT_NOT_NULL(text);
    // cppcheck-suppress nullPointerOutOfMemory
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_UINT((size_t)size, fread(text, 1U, (size_t)size, stream));
    // cppcheck-suppress nullPointerOutOfMemory
    text[size] = '\0';
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    return text;
}

/* Returns the number of separators in the choice sequence that starts at `cursor` and ends at ']'.
 * A sequence has one more value than separators. */
static size_t sequence_separator_count(const char *cursor)
{
    size_t separators = 0U;
    for (const char *scan = cursor; *scan != ']'; ++scan) {
        separators += *scan == ',' ? 1U : 0U;
    }
    return separators;
}

/* Parses the values of the choice sequence that starts at `cursor` into `choices`, which holds
 * `capacity` + 1 values, and returns the number of values. */
static size_t parse_choice_sequence(const char *cursor, uint32_t *choices, size_t capacity)
{
    size_t count = 0U;
    while (*cursor != ']') {
        char *end = NULL;
        const unsigned long value = strtoul(cursor, &end, 10);
        if (end == cursor || value > UINT32_MAX || count > capacity) {
            TEST_FAIL_MESSAGE("the choice sequence of the record is malformed");
        }
        choices[count] = (uint32_t)value;
        ++count;
        cursor = *end == ',' ? end + 1 : end;
    }
    return count;
}

/* The start of a record of the LittleFS campaign of `erase_config` whose cut index is `cut`, up to
 * its fault model. */
#define ERASE_CONFIG_RECORD_START(cut)                                                             \
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","              \
    "\"workload_seed\":539365400,\"cut_operation_index\":" cut ",\"fault_model\":"

/* Finds the one line of `text` that starts with `record_start`, which runs to the opening bracket
 * of the record's choice sequence. Returns that sequence in an array that the caller frees, and
 * stores its length. */
static uint32_t *record_choices(const char *text, const char *record_start, size_t *count_out)
{
    const size_t start_length = strlen(record_start);
    const char *found = NULL;
    size_t match_count = 0U;
    for (const char *line = text; *line != '\0'; line += stream_line_length(line)) {
        if (strncmp(line, record_start, start_length) == 0) {
            found = line;
            ++match_count;
        }
    }
    TEST_ASSERT_EQUAL_UINT(1U, match_count);
    TEST_ASSERT_NOT_NULL(found);
    const char *cursor = found + start_length;
    const size_t capacity = sequence_separator_count(cursor);
    uint32_t *choices = malloc((capacity + 1U) * sizeof(*choices));
    TEST_ASSERT_NOT_NULL(choices);
    *count_out = parse_choice_sequence(cursor, choices, capacity);
    return choices;
}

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

/* The first 16 bytes of the LittleFS device of replay_config after the update of the clean cut at
 * operation 30, read before the recovery mount. They are the superblock of block 0: the revision 1,
 * little-endian (third_party/littlefs/lfs.c:2005); the superblock entry's tag, type 0x0ff and
 * length 8 (lfs.h:107, lfs.c:4512), stored big-endian and XOR-ed with the erased value 0xffffffff
 * (lfs.c:1631 and 1987), which gives f0 0f ff f7; and the magic "littlefs" (lfs.c:4515). */
static const uint8_t superblock_start_bytes[16] = {0x01, 0x00, 0x00, 0x00, 0xf0, 0x0f, 0xff, 0xf7,
                                                   'l',  'i',  't',  't',  'l',  'e',  'f',  's'};

/* A replay with a byte range reads the range from the device after the update, and it keeps the
 * outcome of the replay without one: the clean cut at operation 30 with choice [1] of the test
 * above. The range is the first 16 bytes of the device. */
static void test_replay_with_a_range_reads_it_and_keeps_the_outcome(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};
    uint8_t bytes[16] = {0U};
    struct scan_replay_byte_range range = {
        .address_bytes = 0U, .length_bytes = 16U, .bytes_out = bytes, .captured = false};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case_with_range(littlefs_scan_target(), &replay_config,
                                                      SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U,
                                                      &range, &result));
    TEST_ASSERT_TRUE(range.captured);
    TEST_ASSERT_EQUAL_MEMORY(superblock_start_bytes, bytes, sizeof(bytes));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
}

/* A byte range is refused when it is empty, when it has no buffer, when it reaches past the end of
 * the device, and for a weak-sector case, which has no update to read after. The device of the
 * erase configuration is 8 sectors of 256 bytes, so 2048 bytes. */
static void test_replay_refuses_an_empty_unbuffered_or_out_of_device_byte_range(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};
    uint8_t bytes[16] = {0U};
    struct scan_replay_byte_range empty = {
        .address_bytes = 0U, .length_bytes = 0U, .bytes_out = bytes, .captured = false};
    struct scan_replay_byte_range unbuffered = {
        .address_bytes = 0U, .length_bytes = 16U, .bytes_out = NULL, .captured = false};
    struct scan_replay_byte_range past_end = {
        .address_bytes = 2040U, .length_bytes = 16U, .bytes_out = bytes, .captured = false};
    struct scan_replay_byte_range whole_range = {
        .address_bytes = 0U, .length_bytes = 16U, .bytes_out = bytes, .captured = false};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case_with_range(littlefs_scan_target(), &erase_config,
                                                      SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U,
                                                      &empty, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case_with_range(littlefs_scan_target(), &erase_config,
                                                      SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U,
                                                      &unbuffered, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case_with_range(littlefs_scan_target(), &erase_config,
                                                      SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U,
                                                      &past_end, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case_with_range(littlefs_scan_target(), &erase_config,
                                                      SCAN_FAULT_WEAK_SECTOR, 42U, choices, 1U,
                                                      &whole_range, &result));
}

/* A byte range that ends at the last byte of the 2048-byte device of erase_config is accepted, and
 * so is the last byte alone. */
static void test_replay_byte_range_ending_at_the_device_end_is_accepted(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};
    uint8_t bytes[16] = {0U};
    struct scan_replay_byte_range whole_tail = {
        .address_bytes = 2032U, .length_bytes = 16U, .bytes_out = bytes, .captured = false};
    struct scan_replay_byte_range last_byte = {
        .address_bytes = 2047U, .length_bytes = 1U, .bytes_out = bytes, .captured = false};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case_with_range(littlefs_scan_target(), &erase_config,
                                                      SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U,
                                                      &whole_tail, &result));
    TEST_ASSERT_TRUE(whole_tail.captured);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case_with_range(littlefs_scan_target(), &erase_config,
                                                      SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U,
                                                      &last_byte, &result));
    TEST_ASSERT_TRUE(last_byte.captured);
}

/* A byte range that reaches one byte past the 2048-byte device of erase_config is refused, from
 * the last byte of the device or from its end. A refused range captures nothing and leaves the
 * result as it was. */
static void test_replay_byte_range_one_byte_past_the_device_end_is_refused(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};
    const struct scan_replay_result untouched = {0};
    uint8_t bytes[16] = {0U};
    struct scan_replay_byte_range past_tail = {
        .address_bytes = 2033U, .length_bytes = 16U, .bytes_out = bytes, .captured = false};
    struct scan_replay_byte_range past_end = {
        .address_bytes = 2048U, .length_bytes = 1U, .bytes_out = bytes, .captured = false};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case_with_range(littlefs_scan_target(), &erase_config,
                                                      SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U,
                                                      &past_tail, &result));
    TEST_ASSERT_FALSE(past_tail.captured);
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &result, sizeof(result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case_with_range(littlefs_scan_target(), &erase_config,
                                                      SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U,
                                                      &past_end, &result));
    TEST_ASSERT_FALSE(past_end.captured);
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &result, sizeof(result));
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
                                           SCAN_FAULT_INVALID, 30U, choices, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 30U, NULL, 1U, &result));
}

/* The torn-erase record at cut 105 of the LittleFS scan in 8x256-prog16 replays to its recorded
 * outcome: the recovered state matches a complete update, and the two mounts and the write probe
 * pass. */
static void test_replayed_torn_erase_reproduces_the_recorded_outcome(void)
{
    char *output = campaign_output(&erase_config);
    size_t choice_count = 0U;
    uint32_t *choices = record_choices(
        output, ERASE_CONFIG_RECORD_START("105") "\"torn_erase\",\"choice_sequence\":[",
        &choice_count);
    struct scan_replay_result result = {0};
    const enum scan_status status =
        scan_replay_case(littlefs_scan_target(), &erase_config, SCAN_FAULT_TORN_ERASE, 105U,
                         choices, choice_count, &result);
    free(choices);
    free(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

/* The weak-sector record of the same scan starts its update at operation 42 and commits. The case
 * has no cut, and it replays only at the index where its update starts. */
static void test_replayed_weak_sector_case_reproduces_the_recorded_outcome(void)
{
    char *output = campaign_output(&erase_config);
    size_t choice_count = 0U;
    uint32_t *choices = record_choices(
        output, ERASE_CONFIG_RECORD_START("42") "\"weak_sector\",\"choice_sequence\":[",
        &choice_count);
    struct scan_replay_result result = {0};
    const enum scan_status status =
        scan_replay_case(littlefs_scan_target(), &erase_config, SCAN_FAULT_WEAK_SECTOR, 42U,
                         choices, choice_count, &result);
    struct scan_replay_result other_index_result = {0};
    const enum scan_status other_index_status =
        scan_replay_case(littlefs_scan_target(), &erase_config, SCAN_FAULT_WEAK_SECTOR, 43U,
                         choices, choice_count, &other_index_result);
    free(choices);
    free(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, other_index_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_FALSE(result.cut_triggered);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("update committed with weak-sector choices", result.details);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

/* A retry campaign records no weak-sector case, so the replay refuses a weak-sector case with the
 * retry on, at the index where the plain campaign records one. */
static void test_replay_refuses_a_weak_sector_case_of_a_retry_campaign(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};
    struct scan_config retry_config = erase_config;
    retry_config.retry_interrupted_update = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &retry_config,
                                           SCAN_FAULT_WEAK_SECTOR, 42U, choices, 1U, &result));
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.details);
}

/* A torn erase replays only at an index whose operation in the update is an erase; the LittleFS
 * update in 16x4096-prog1 erases nothing. */
static void test_replay_refuses_an_index_of_another_operation(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_TORN_ERASE, 30U, choices, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &erase_config,
                                           SCAN_FAULT_TORN_ERASE, 104U, choices, 1U, &result));
}

/* The replay refuses a NULL target, configuration or result, and a geometry that the target
 * rejects. */
static void test_replay_refuses_null_arguments_and_an_unsupported_geometry(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};
    struct scan_config one_sector = replay_config;

    one_sector.flash_geometry.sector_count = 1U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_replay_case(NULL, &replay_config, SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), NULL, SCAN_FAULT_CLEAN_CUT, 30U,
                                           choices, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U, NULL));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &one_sector,
                                           SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U, &result));
}

/* A cut index that the update has already passed cannot be armed, so the replay refuses it. */
static void test_replay_refuses_a_cut_index_the_update_has_passed(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 1U, choices, 1U, &result));
}

/* A cut index past the last operation of the update never fires. The update completes, the case
 * reports no cut and no violated rule, and it uses only the phase that arming draws. */
static void test_replay_past_the_last_operation_reports_no_cut(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 100000U, choices, 1U, &result));
    TEST_ASSERT_FALSE(result.cut_triggered);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("fault target was not a matching operation type or sector",
                             result.details);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

/* The switched campaign's record at cut 105 holds one draw, the recovery phase 2, which draws no
 * bit state and leaves the sector erased. Replayed with the switch, the erase is the recorded one
 * and the recovered state matches a complete update. Replayed without it, the generic rule draws a
 * bit state from the same sequence: the first bit reads the value 2 as unstable, the second bit has
 * no value, the erase fails with CHOICE_ERROR, and the update returns IO_ERROR with no power cut.
 */
static void test_replayed_pre_programming_torn_erase_needs_its_switch(void)
{
    char *output = campaign_output(&pre_erase_config);
    size_t choice_count = 0U;
    uint32_t *choices = record_choices(
        output, ERASE_CONFIG_RECORD_START("105") "\"torn_erase\",\"choice_sequence\":[",
        &choice_count);
    struct scan_replay_result switched = {0};
    struct scan_replay_result generic = {0};
    const enum scan_status switched_status =
        scan_replay_case(littlefs_scan_target(), &pre_erase_config, SCAN_FAULT_TORN_ERASE, 105U,
                         choices, choice_count, &switched);
    const enum scan_status generic_status =
        scan_replay_case(littlefs_scan_target(), &erase_config, SCAN_FAULT_TORN_ERASE, 105U,
                         choices, choice_count, &generic);
    free(choices);
    free(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, switched_status);
    TEST_ASSERT_TRUE(switched.cut_triggered);
    TEST_ASSERT_NULL(switched.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", switched.details);
    TEST_ASSERT_FALSE(switched.choices_exhausted);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR, generic_status);
}

/* The whole record of the torn erase at cut 105 in the switched campaign. Its choice sequence holds
 * the phase draw alone, 2, which is the recovery phase: that phase draws no bit state. */
static void test_pre_programming_campaign_writes_the_phase_as_the_torn_erase_draw(void)
{
    static const char expected_record[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":105,\"fault_model\":\"torn_erase\","
        "\"choice_sequence\":[2],\"violation_rule\":null,"
        "\"details\":\"recovered state matches a complete update state\"}";
    char *output = campaign_output(&pre_erase_config);
    const char *found = strstr(output, expected_record);
    TEST_ASSERT_NOT_NULL(found);
    TEST_ASSERT_NULL(strstr(found + 1, expected_record));
    TEST_ASSERT_EQUAL_CHAR('\n', found[strlen(expected_record)]);
    free(output);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pre_programming_campaign_writes_the_phase_as_the_torn_erase_draw);
    RUN_TEST(test_replayed_pre_programming_torn_erase_needs_its_switch);
    RUN_TEST(test_replayed_clean_cut_reproduces_the_recorded_outcome);
    RUN_TEST(test_replay_with_a_range_reads_it_and_keeps_the_outcome);
    RUN_TEST(test_replay_refuses_an_empty_unbuffered_or_out_of_device_byte_range);
    RUN_TEST(test_replay_byte_range_ending_at_the_device_end_is_accepted);
    RUN_TEST(test_replay_byte_range_one_byte_past_the_device_end_is_refused);
    RUN_TEST(test_replay_reports_a_sequence_that_runs_out);
    RUN_TEST(test_replay_refuses_invalid_arguments);
    RUN_TEST(test_replay_refuses_null_arguments_and_an_unsupported_geometry);
    RUN_TEST(test_replay_refuses_a_cut_index_the_update_has_passed);
    RUN_TEST(test_replay_past_the_last_operation_reports_no_cut);
    RUN_TEST(test_replayed_torn_erase_reproduces_the_recorded_outcome);
    RUN_TEST(test_replayed_weak_sector_case_reproduces_the_recorded_outcome);
    RUN_TEST(test_replay_refuses_an_index_of_another_operation);
    RUN_TEST(test_replay_refuses_a_weak_sector_case_of_a_retry_campaign);
    return UNITY_END();
}
