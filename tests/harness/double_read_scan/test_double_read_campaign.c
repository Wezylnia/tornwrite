/* Statuses and outcomes that no test reaches: NO_MEMORY, from host allocations; DEVICE_ERROR, which
 * the run returns when the simulator or the library fails on a supported geometry, and the checker
 * when the run's device does not hold a byte of an operation that it completed; COUNTER_OVERFLOW,
 * which the record builder returns for a record longer than its counters hold; and a preload whose
 * plan is not reached, which no geometry of the scan targets gives, as test_scan_preload.c notes.
 */

/* fmemopen is a POSIX.1-2008 function. */
/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <double_read/double_read.h>
#include <double_read_scan/campaign.h>
#include <explore/explore.h>
#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <unity.h>

/* LittleFS on 16 sectors of 4096 bytes, read and programmed one byte at a time, with the workload
 * seed 0x20261018 (539365400). Its update programs at the operations 33, 35 and 117, so the
 * campaign has three cases. A cut of a one-byte program leaves one deferred byte, and with no value
 * change each case makes 4 runs with the choices {0}, {1}, {2, 0} and {2, 1}, as
 * tests/harness/explore/test_explore_case.c derives. Only runs 3 and 4 make the byte unstable, and
 * both read it at the same operations, so each site has 2 events in 2 runs, first in run 3 with the
 * choices {2, 0}. The torn bytes are 4337 for cut 33, 4353 for cut 35 and 4394 for cut 117. Each
 * read of them is in lfs_dir_fetchmatch, which the call stacks show; sites with the same operation
 * differ by the harness calls above the library:
 * - cut 33: instance 2 reads byte 4337 once, at operation 36 of its mount; instance 3 reads it
 * again at operation 43 of its mount, a read by a later instance, and erases its sector at
 * operation 55;
 * - cut 35: lfs_kv_get of instance 2 at operations 88 and 112, the mount of instance 3 at 136, and
 *   lfs_kv_get at 186 and 210 and lfs_kv_put at 214 of instance 3;
 * - cut 117: the same six reads, at 173, 199, 225, 277, 303 and 307, through lfs_bd_crc.
 * The totals are 3 records, 12 runs, 13 sites, 20 reads again by one instance (10 in each of the
 * cuts 35 and 117) and 6 by a later instance (2 in each case). */
static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

#define LINE_CAPACITY 4096U
#define LINE_COUNT    32U

#define EXPLORE_LINE(type, cut, runs, states, complete)                                            \
    "{\"schema_version\":1,\"record_type\":\"" type "\",\"library\":\"littlefs\","                 \
    "\"workload_seed\":539365400,\"cut_operation_index\":" cut ",\"max_value_changes\":0,"         \
    "\"max_runs_per_case\":" runs ",\"state_pruning\":true,\"run_count\":" states                  \
    ",\"pruned_run_count\":0,\"state_count\":" states ",\"violating_run_count\":0,"                \
    "\"first_violation_run\":0,\"complete\":" complete ",\"violation_rule\":null,"                 \
    "\"details\":\"no explored run violated an oracle rule\",\"choice_sequence\":[]}\n"

#define SITE_START(cut, units, event)                                                              \
    "{\"schema_version\":1,\"record_type\":\"double_read_site\",\"library\":\"littlefs\","         \
    "\"workload_seed\":539365400,\"cut_operation_index\":" cut ",\"max_value_changes\":0,"         \
    "\"retry_interrupted_update\":false,\"preload_before_update\":false,"                          \
    "\"choose_completed_units\":" units ",\"event\":\"" event "\",\"call_stack\":["

#define SITE_END(events, runs, first_run, choices, operation, instance, byte)                      \
    "],\"event_count\":" events ",\"run_count\":" runs ",\"first_run\":" first_run ","             \
    "\"first_choice_sequence\":[" choices "],\"first_operation_index\":" operation                 \
    ",\"first_instance\":" instance ",\"first_byte_address\":" byte "}\n"

#define ONE   "read_again_by_one_instance"
#define LATER "read_again_by_a_later_instance"

/* One site line of the LittleFS campaign: its start up to the call stack and its end after it. */
struct expected_site {
    const char *start;
    const char *end;
};

void setUp(void)
{
}

void tearDown(void)
{
}

static FILE *open_stream(void)
{
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("no temporary file for the records");
    }
    return stream;
}

/* Reads the lines of `stream` into `lines`, closes it, and returns their number. */
static size_t read_lines(FILE *stream, char lines[][LINE_CAPACITY], size_t capacity)
{
    size_t count = 0U;

    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    while (count < capacity && fgets(lines[count], LINE_CAPACITY, stream) != NULL) {
        ++count;
    }
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    return count;
}

/* Checks that `line` is `start`, a call stack of decimal offsets, and `end`. */
static void expect_site(const char *line, const struct expected_site *site, size_t index)
{
    char message[32];
    const size_t start_length = strlen(site->start);
    const size_t end_length = strlen(site->end);
    const size_t length = strlen(line);

    (void)snprintf(message, sizeof(message), "line %u", (unsigned)index);
    TEST_ASSERT_EQUAL_STRING_LEN_MESSAGE(site->start, line, start_length, message);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(length - start_length - end_length,
                                   strspn(&line[start_length], "0123456789,"), message);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(site->end, &line[length - end_length], message);
}

static void test_campaign_writes_each_case_record_and_then_its_sites(void)
{
    static const struct expected_site sites_33[1] = {
        {SITE_START("33", "false", LATER), SITE_END("2", "2", "3", "2,0", "43", "3", "4337")}};
    static const struct expected_site sites_35[6] = {
        {SITE_START("35", "false", ONE), SITE_END("2", "2", "3", "2,0", "88", "2", "4353")},
        {SITE_START("35", "false", ONE), SITE_END("2", "2", "3", "2,0", "112", "2", "4353")},
        {SITE_START("35", "false", LATER), SITE_END("2", "2", "3", "2,0", "136", "3", "4353")},
        {SITE_START("35", "false", ONE), SITE_END("2", "2", "3", "2,0", "186", "3", "4353")},
        {SITE_START("35", "false", ONE), SITE_END("2", "2", "3", "2,0", "210", "3", "4353")},
        {SITE_START("35", "false", ONE), SITE_END("2", "2", "3", "2,0", "214", "3", "4353")}};
    static const struct expected_site sites_117[6] = {
        {SITE_START("117", "false", ONE), SITE_END("2", "2", "3", "2,0", "173", "2", "4394")},
        {SITE_START("117", "false", ONE), SITE_END("2", "2", "3", "2,0", "199", "2", "4394")},
        {SITE_START("117", "false", LATER), SITE_END("2", "2", "3", "2,0", "225", "3", "4394")},
        {SITE_START("117", "false", ONE), SITE_END("2", "2", "3", "2,0", "277", "3", "4394")},
        {SITE_START("117", "false", ONE), SITE_END("2", "2", "3", "2,0", "303", "3", "4394")},
        {SITE_START("117", "false", ONE), SITE_END("2", "2", "3", "2,0", "307", "3", "4394")}};
    static char lines[LINE_COUNT][LINE_CAPACITY];
    const struct explore_limits limits = {0U, 4096U, true};
    struct double_read_scan_summary summary;
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_scan_run_campaign(littlefs_scan_target(), &littlefs_config,
                                                        &limits, stream, &summary));
    TEST_ASSERT_EQUAL_UINT(16U, read_lines(stream, lines, LINE_COUNT));
    TEST_ASSERT_EQUAL_STRING(EXPLORE_LINE("explore_result", "33", "4096", "4", "true"), lines[0]);
    expect_site(lines[1], &sites_33[0], 1U);
    TEST_ASSERT_EQUAL_STRING(EXPLORE_LINE("explore_result", "35", "4096", "4", "true"), lines[2]);
    for (size_t index = 0U; index < 6U; ++index) {
        expect_site(lines[3U + index], &sites_35[index], 3U + index);
    }
    TEST_ASSERT_EQUAL_STRING(EXPLORE_LINE("explore_result", "117", "4096", "4", "true"), lines[9]);
    for (size_t index = 0U; index < 6U; ++index) {
        expect_site(lines[10U + index], &sites_117[index], 10U + index);
    }
    TEST_ASSERT_EQUAL_UINT64(3U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(12U, summary.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(13U, summary.site_count);
    TEST_ASSERT_EQUAL_UINT64(20U, summary.events[DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE]);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.events[DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE]);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.events[DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED]);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.events[DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ]);
    TEST_ASSERT_FALSE(summary.preload_not_reached);
}

/* With chosen units and a limit of 3 runs, each case takes the choices {0, 0}, {0, 1} and
 * {0, 2, 0}: zero completed units, so the torn byte is the program's first byte. In the first case
 * it is byte 4302, and run 3 makes it unstable and reads 0. The case's record is an
 * explore_units_result that is not complete, and its first site, whose switch says chosen units, is
 * the second read of byte 4302 by instance 2, at operation 79: one event in one run. The first site
 * of the second case comes from run 1, {0, 0}: its torn program of 41 bytes at 4343 is left erased
 * after its first byte, and the program of instance 3 at operation 54 covers 27 of those bytes,
 * 4356 to 4382, that no read covered since the cut: 27 events, one per byte, in one run. */
static void test_campaign_writes_the_chosen_units_switch_into_its_records(void)
{
    static const struct expected_site first_site = {
        SITE_START("33", "true", ONE), SITE_END("1", "1", "3", "0,2,0", "79", "2", "4302")};
    static const struct expected_site program_site = {
        SITE_START("35", "true", "programmed_without_a_read"),
        SITE_END("27", "1", "1", "0,0", "54", "3", "4356")};
    static char lines[LINE_COUNT][LINE_CAPACITY];
    struct scan_config config = littlefs_config;
    const struct explore_limits limits = {0U, 3U, true};
    struct double_read_scan_summary summary;
    FILE *stream = open_stream();

    config.choose_completed_units = true;
    TEST_ASSERT_EQUAL_INT(
        DOUBLE_READ_STATUS_OK,
        double_read_scan_run_campaign(littlefs_scan_target(), &config, &limits, stream, &summary));
    (void)read_lines(stream, lines, LINE_COUNT);
    TEST_ASSERT_EQUAL_STRING(EXPLORE_LINE("explore_units_result", "33", "3", "3", "false"),
                             lines[0]);
    expect_site(lines[1], &first_site, 1U);
    TEST_ASSERT_EQUAL_STRING(EXPLORE_LINE("explore_units_result", "35", "3", "3", "false"),
                             lines[7]);
    expect_site(lines[8], &program_site, 8U);
}

/* Fills the summary, runs the campaign with the given arguments, expects `expected`, and checks
 * that the summary is cleared. */
static void expect_refused(const struct scan_target *target, const struct scan_config *config,
                           const struct explore_limits *limits, FILE *stream,
                           enum double_read_status expected)
{
    struct double_read_scan_summary summary;

    memset(&summary, 0xA5, sizeof(summary));
    TEST_ASSERT_EQUAL_INT(expected,
                          double_read_scan_run_campaign(target, config, limits, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.site_count);
    for (size_t kind = 0U; kind < DOUBLE_READ_EVENT_KIND_COUNT; ++kind) {
        TEST_ASSERT_EQUAL_UINT64(0U, summary.events[kind]);
    }
    TEST_ASSERT_FALSE(summary.preload_not_reached);
}

static void test_campaign_refuses_bad_arguments_and_clears_the_summary(void)
{
    const struct explore_limits limits = {0U, 4096U, true};
    const struct explore_limits no_runs = {0U, 0U, true};
    FILE *stream = open_stream();

    expect_refused(NULL, &littlefs_config, &limits, stream, DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    expect_refused(littlefs_scan_target(), NULL, &limits, stream,
                   DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    expect_refused(littlefs_scan_target(), &littlefs_config, NULL, stream,
                   DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    expect_refused(littlefs_scan_target(), &littlefs_config, &limits, NULL,
                   DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    expect_refused(littlefs_scan_target(), &littlefs_config, &no_runs, stream,
                   DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_scan_run_campaign(littlefs_scan_target(), &littlefs_config,
                                                        &limits, stream, NULL));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The campaign of the first test, with a stream that cannot be written: the first record fails. */
static void test_campaign_with_a_stream_that_cannot_be_written_reports_io_error(void)
{
    const struct explore_limits limits = {0U, 4096U, true};
    FILE *stream = fopen("/dev/null", "r");

    TEST_ASSERT_NOT_NULL(stream);
    expect_refused(littlefs_scan_target(), &littlefs_config, &limits, stream,
                   DOUBLE_READ_STATUS_IO_ERROR);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The campaign of the first test, on an unbuffered stream that holds the two records of the first
 * case and 64 bytes more: the record of the second case, of more than 300 bytes, fails after the
 * first case is counted, and the summary is cleared. The 64 bytes hold the longer call stack of the
 * second campaign, which runs one frame deeper, under expect_refused. */
static void test_campaign_that_fails_in_a_later_case_clears_the_summary(void)
{
    static char lines[LINE_COUNT][LINE_CAPACITY];
    static char buffer[2U * LINE_CAPACITY];
    const struct explore_limits limits = {0U, 4096U, true};
    struct double_read_scan_summary summary;
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_scan_run_campaign(littlefs_scan_target(), &littlefs_config,
                                                        &limits, stream, &summary));
    TEST_ASSERT_EQUAL_UINT(16U, read_lines(stream, lines, LINE_COUNT));
    FILE *short_stream = fmemopen(buffer, strlen(lines[0]) + strlen(lines[1]) + 64U, "w");
    TEST_ASSERT_NOT_NULL(short_stream);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, setvbuf(short_stream, NULL, _IONBF, 0U));
    expect_refused(littlefs_scan_target(), &littlefs_config, &limits, short_stream,
                   DOUBLE_READ_STATUS_IO_ERROR);
    TEST_ASSERT_EQUAL_INT(0, fclose(short_stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_campaign_writes_each_case_record_and_then_its_sites);
    RUN_TEST(test_campaign_writes_the_chosen_units_switch_into_its_records);
    RUN_TEST(test_campaign_refuses_bad_arguments_and_clears_the_summary);
    RUN_TEST(test_campaign_with_a_stream_that_cannot_be_written_reports_io_error);
    RUN_TEST(test_campaign_that_fails_in_a_later_case_clears_the_summary);
    return UNITY_END();
}
