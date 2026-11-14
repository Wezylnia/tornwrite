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
#include <stdlib.h>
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
    EXPLORE_LINE_UNITS("false", type, cut, runs, states, complete)
#define EXPLORE_LINE_UNITS(units, type, cut, runs, states, complete)                               \
    "{\"schema_version\":2,\"record_type\":\"" type "\",\"library\":\"littlefs\","                 \
    "\"workload_seed\":539365400,\"cut_operation_index\":" cut ",\"cut_kind\":\"program\","        \
    "\"max_value_changes\":0,"                                                                     \
    "\"max_runs_per_case\":" runs                                                                  \
    ",\"state_pruning\":true,\"retry_interrupted_update\":false,\"preload_before_update\":false,"  \
    "\"choose_completed_units\":" units ",\"resident_keys\":false,\"preload_collection\":false,"   \
    "\"program_settles_unstable_bits\":false,"                                                     \
    "\"max_mixed_bytes\":0,\"max_erase_deviations\":0,\"hold_reads_until_released\":false,"        \
    "\"run_count\":" states ",\"pruned_run_count\":0,\"state_count\":" states                      \
    ",\"violating_run_count\":0,"                                                                  \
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
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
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
    const struct explore_limits limits = {0U, 3U, true, false, 0U, 0U, false};
    struct double_read_scan_summary summary;
    FILE *stream = open_stream();

    config.choose_completed_units = true;
    TEST_ASSERT_EQUAL_INT(
        DOUBLE_READ_STATUS_OK,
        double_read_scan_run_campaign(littlefs_scan_target(), &config, &limits, stream, &summary));
    (void)read_lines(stream, lines, LINE_COUNT);
    TEST_ASSERT_EQUAL_STRING(
        EXPLORE_LINE_UNITS("true", "explore_units_result", "33", "3", "3", "false"), lines[0]);
    expect_site(lines[1], &first_site, 1U);
    TEST_ASSERT_EQUAL_STRING(
        EXPLORE_LINE_UNITS("true", "explore_units_result", "35", "3", "3", "false"), lines[7]);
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
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    const struct explore_limits no_runs = {0U, 0U, true, false, 0U, 0U, false};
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
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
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
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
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

/* LittleFS on the same geometry, with the choice of completed units. Its case of cut 33 at the
 * bound of one value change has 316 runs, 56 of them pruned, and 4 violating runs, the first of
 * them run 310, which breaks recovery_not_writable. Its explore_units_result record and its 13 site
 * records are those of the double-read repeat of 2026-11-08, and the test reads the records of this
 * campaign. */
static const struct scan_config littlefs_units_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .choose_completed_units = true,
};

#define RESULT_LINE_CAPACITY 4096U
#define RESULT_LINE_COUNT    512U
#define VIOLATING_SITE_COUNT 13U
#define VIOLATING_RUN_COUNT  316U

/* Reads the lines of `stream` into `lines`, closes it, and returns their number. */
static size_t read_result_lines(FILE *stream, char lines[][RESULT_LINE_CAPACITY])
{
    size_t count = 0U;

    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    while (count < RESULT_LINE_COUNT && fgets(lines[count], RESULT_LINE_CAPACITY, stream) != NULL) {
        ++count;
    }
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    return count;
}

/* Returns the decimal value that follows `key` in `line`, such as "\"run_number\":". */
static uint64_t field_value(const char *line, const char *key)
{
    const char *value = strstr(line, key);

    TEST_ASSERT_NOT_NULL(value);
    return strtoull(value + strlen(key), NULL, 10);
}

/* Stores the site numbers of a run result line in `numbers`, in order, and returns their count. */
static size_t site_numbers_of(const char *line, uint64_t *numbers, size_t capacity)
{
    static const char key[] = "\"site_numbers\":[";
    const char *cursor = strstr(line, key);
    size_t count = 0U;

    TEST_ASSERT_NOT_NULL(cursor);
    cursor += strlen(key);
    while (*cursor != ']') {
        char *end = NULL;
        const unsigned long long number = strtoull(cursor, &end, 10);

        if (end == cursor || count >= capacity) {
            TEST_FAIL_MESSAGE("malformed site numbers in a run result");
        }
        numbers[count++] = number;
        cursor = end;
        if (*cursor == ',') {
            ++cursor;
        }
    }
    return count;
}

/* The site records of the lines, in their order: their run counts go in `site_run_counts`, from the
 * index 1, and their number is returned. */
static size_t collect_site_run_counts(char lines[][RESULT_LINE_CAPACITY], size_t line_count,
                                      uint64_t *site_run_counts)
{
    size_t sites = 0U;

    for (size_t index = 0U; index < line_count; ++index) {
        if (strstr(lines[index], "\"record_type\":\"double_read_site\"") != NULL) {
            ++sites;
            site_run_counts[sites] = field_value(lines[index], "\"run_count\":");
        }
    }
    return sites;
}

/* What the run result lines of a campaign hold. */
struct run_result_totals {
    size_t runs;
    size_t violating;
    size_t pruned;
    size_t first_violating_line;
};

/* Counts the run result lines, and adds each site number that a line names to `listed`. A site
 * number outside the site records fails the test. */
static struct run_result_totals count_run_results(char lines[][RESULT_LINE_CAPACITY],
                                                  size_t line_count, uint64_t *listed)
{
    static uint64_t numbers[VIOLATING_SITE_COUNT];
    struct run_result_totals totals = {0U, 0U, 0U, 0U};

    for (size_t index = 0U; index < line_count; ++index) {
        if (strstr(lines[index], "\"record_type\":\"double_read_run_result\"") != NULL) {
            const size_t count = site_numbers_of(lines[index], numbers, VIOLATING_SITE_COUNT);

            ++totals.runs;
            totals.pruned += strstr(lines[index], "\"pruned\":true") != NULL;
            if (strstr(lines[index], "\"violation_rule\":\"") != NULL) {
                ++totals.violating;
                if (totals.violating == 1U) {
                    totals.first_violating_line = index;
                }
            }
            for (size_t position = 0U; position < count; ++position) {
                if (numbers[position] == 0U || numbers[position] > VIOLATING_SITE_COUNT) {
                    TEST_FAIL_MESSAGE("a run result names a site number outside the site records");
                }
                ++listed[numbers[position]];
            }
        }
    }
    return totals;
}

/* The run results name the site records that hold their events. For each site record, the number of
 * run results that name it is its run count; the 316 runs, 4 violating runs and 56 pruned runs are
 * the counts of the case's explore record, and the first violating run is run 310. */
static void test_run_results_agree_with_the_site_records_of_a_violating_littlefs_case(void)
{
    static char lines[RESULT_LINE_COUNT][RESULT_LINE_CAPACITY];
    static const uint64_t cut_list[1] = {33U};
    static const struct double_read_scan_options options = {
        .run_results = true, .cut_indices = cut_list, .cut_count = 1U};
    const struct explore_limits limits = {1U, 4096U, true, false, 0U, 0U, false};
    struct double_read_scan_summary summary = {0};
    uint64_t site_run_counts[VIOLATING_SITE_COUNT + 1U] = {0};
    uint64_t listed[VIOLATING_SITE_COUNT + 1U] = {0};
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK, double_read_scan_run_campaign_with_options(
                                                     littlefs_scan_target(), &littlefs_units_config,
                                                     &limits, &options, stream, &summary));
    const size_t line_count = read_result_lines(stream, lines);
    const size_t sites = collect_site_run_counts(lines, line_count, site_run_counts);
    const struct run_result_totals totals = count_run_results(lines, line_count, listed);

    TEST_ASSERT_EQUAL_UINT(VIOLATING_SITE_COUNT, sites);
    TEST_ASSERT_EQUAL_UINT(VIOLATING_RUN_COUNT, totals.runs);
    TEST_ASSERT_EQUAL_UINT(4U, totals.violating);
    TEST_ASSERT_EQUAL_UINT(56U, totals.pruned);
    TEST_ASSERT_EQUAL_UINT64(310U,
                             field_value(lines[totals.first_violating_line], "\"run_number\":"));
    TEST_ASSERT_NOT_NULL(
        strstr(lines[totals.first_violating_line], "\"violation_rule\":\"recovery_not_writable\""));
    TEST_ASSERT_EQUAL_UINT64(VIOLATING_RUN_COUNT, summary.run_count);
    TEST_ASSERT_EQUAL_UINT64(4U, summary.violating_run_count);
    for (size_t site = 1U; site <= sites; ++site) {
        TEST_ASSERT_EQUAL_UINT64(site_run_counts[site], listed[site]);
    }
}

/* Runs the LittleFS campaign with the bounds of the cut-list tests and `options`, into `stream`. */
static void run_cut_list_campaign(const struct double_read_scan_options *options, FILE *stream,
                                  struct double_read_scan_summary *summary)
{
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK, double_read_scan_run_campaign_with_options(
                                                     littlefs_scan_target(), &littlefs_config,
                                                     &limits, options, stream, summary));
}

static void test_cut_list_writes_the_records_of_the_listed_case_only(void)
{
    static char all_lines[LINE_COUNT][LINE_CAPACITY];
    static char cut_lines[LINE_COUNT][LINE_CAPACITY];
    static const uint64_t cut_list[1] = {35U};
    static const struct double_read_scan_options everything = {0};
    static const struct double_read_scan_options only_35 = {
        .run_results = false, .cut_indices = cut_list, .cut_count = 1U};
    const struct double_read_scan_options *campaigns[2] = {&everything, &only_35};
    FILE *streams[2] = {open_stream(), open_stream()};
    struct double_read_scan_summary summary;
    size_t expected = 0U;

    /* One call site runs both campaigns, so that the call stacks of their records are the same. */
    for (size_t campaign = 0U; campaign < 2U; ++campaign) {
        run_cut_list_campaign(campaigns[campaign], streams[campaign], &summary);
    }
    const size_t all_count = read_lines(streams[0], all_lines, LINE_COUNT);
    const size_t cut_count = read_lines(streams[1], cut_lines, LINE_COUNT);
    for (size_t index = 0U; index < all_count; ++index) {
        if (strstr(all_lines[index], "\"cut_operation_index\":35,") != NULL) {
            TEST_ASSERT_EQUAL_STRING(all_lines[index], cut_lines[expected]);
            ++expected;
        }
    }
    TEST_ASSERT_EQUAL_UINT(7U, expected);
    TEST_ASSERT_EQUAL_UINT(expected, cut_count);
}

/* A cut that is not a program operation of the update, and a cut list with no array, are refused
 * before any run: nothing is written and the summary is cleared. */
static void test_cut_list_with_a_cut_that_is_not_a_program_target_is_refused(void)
{
    static const uint64_t not_a_target[1] = {34U};
    static const struct double_read_scan_options refused = {
        .run_results = false, .cut_indices = not_a_target, .cut_count = 1U};
    static const struct double_read_scan_options no_array = {
        .run_results = false, .cut_indices = NULL, .cut_count = 1U};
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    struct double_read_scan_summary summary;
    FILE *stream = open_stream();

    memset(&summary, 0xA5, sizeof(summary));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_scan_run_campaign_with_options(littlefs_scan_target(),
                                                                     &littlefs_config, &limits,
                                                                     &refused, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.run_count);
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_scan_run_campaign_with_options(littlefs_scan_target(),
                                                                     &littlefs_config, &limits,
                                                                     &no_array, stream, &summary));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT64(INT64_C(0), (int64_t)ftell(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_run_results_agree_with_the_site_records_of_a_violating_littlefs_case);
    RUN_TEST(test_cut_list_writes_the_records_of_the_listed_case_only);
    RUN_TEST(test_cut_list_with_a_cut_that_is_not_a_program_target_is_refused);
    RUN_TEST(test_campaign_writes_each_case_record_and_then_its_sites);
    RUN_TEST(test_campaign_writes_the_chosen_units_switch_into_its_records);
    RUN_TEST(test_campaign_refuses_bad_arguments_and_clears_the_summary);
    RUN_TEST(test_campaign_with_a_stream_that_cannot_be_written_reports_io_error);
    RUN_TEST(test_campaign_that_fails_in_a_later_case_clears_the_summary);
    return UNITY_END();
}
