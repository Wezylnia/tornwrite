#include <stdint.h>
#include <stdio.h>

#include <scan/record.h>
#include <scan/target.h>

#include "scan_internal.h"
#include "stream_checks.h"
#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static struct scan_record clean_cut_record(void)
{
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 0U,
        .cut_operation_index = 1U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = NULL,
        .choice_count = 0U,
        .violation_rule = NULL,
        .details = "ok",
    };
    return record;
}

static void test_record_escapes_strings_and_writes_choices_in_order(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":42,\"cut_operation_index\":8,"
        "\"fault_model\":\"torn_program\",\"choice_sequence\":[2,0,19],"
        "\"violation_rule\":\"lost acknowledged write\","
        "\"details\":\"line one\\nquoted \\\"text\\\" and \\\\ slash\"}\n";
    const uint32_t choices[] = {2U, 0U, 19U};
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 42U,
        .cut_operation_index = 8U,
        .fault_model = SCAN_FAULT_TORN_PROGRAM,
        .choice_sequence = choices,
        .choice_count = sizeof(choices) / sizeof(choices[0]),
        .violation_rule = "lost acknowledged write",
        .details = "line one\nquoted \"text\" and \\ slash",
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_success_record_uses_null_violation_and_empty_choices(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":0,\"cut_operation_index\":1,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"ok\"}\n";
    const struct scan_record record = clean_cut_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_every_short_control_character_and_other_controls_are_escaped(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":0,\"cut_operation_index\":1,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[],\"violation_rule\":null,"
        "\"details\":\"\\b\\f\\n\\r\\t\\u0001\"}\n";
    struct scan_record record = clean_cut_record();
    record.details = "\b\f\n\r\t\001";
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_valid_utf8_sequences_of_every_length_are_preserved(void)
{
    static const char utf8_text[] = "\xC2\x80\xDF\xBF\xE0\xA0\x80\xE1\x80\x80\xEC\xBF\xBF"
                                    "\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBF\xF0\x90\x80\x80"
                                    "\xF1\x80\x80\x80\xF3\xBF\xBF\xBF\xF4\x8F\xBF\xBF";
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":0,\"cut_operation_index\":1,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\""
        "\xC2\x80\xDF\xBF\xE0\xA0\x80\xE1\x80\x80\xEC\xBF\xBF"
        "\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBF\xF0\x90\x80\x80"
        "\xF1\x80\x80\x80\xF3\xBF\xBF\xBF\xF4\x8F\xBF\xBF\"}\n";
    struct scan_record record = clean_cut_record();
    record.details = utf8_text;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_malformed_utf8_sequences_are_rejected_without_output(void)
{
    static const char *const invalid_values[] = {
        "\x80",
        "\xC0\xAF",
        "\xC2",
        "\xC2"
        "A",
        "\xE0\x80\x80",
        "\xED\xA0\x80",
        "\xE1\x80"
        "A",
        "\xF0\x80\x80\x80",
        "\xF1\x80\x80"
        "A",
        "\xF4\x90\x80\x80",
        "\xF5\x80\x80\x80",
    };
    struct scan_record record = clean_cut_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    for (size_t index = 0U; index < sizeof(invalid_values) / sizeof(invalid_values[0]); ++index) {
        record.details = invalid_values[index];
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    }
    record.details = "ok";
    record.violation_rule = invalid_values[4];
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_structurally_invalid_records_are_rejected_without_output(void)
{
    struct scan_record record = clean_cut_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    record.cut_operation_index = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.cut_operation_index = 1U;
    record.fault_model = SCAN_FAULT_INVALID;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.fault_model = SCAN_FAULT_CLEAN_CUT;
    record.choice_count = 1U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.choice_count = 0U;
    record.library = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.library = "littlefs";
    record.details = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.details = "ok";
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(NULL, &record));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, NULL));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_every_fault_model_has_its_stable_name(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":9,\"cut_operation_index\":2,\"fault_model\":\"torn_erase\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"ok\"}\n"
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":9,\"cut_operation_index\":2,\"fault_model\":\"weak_sector\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"ok\"}\n";
    const enum scan_fault_model fault_models[] = {SCAN_FAULT_TORN_ERASE, SCAN_FAULT_WEAK_SECTOR};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    for (size_t index = 0U; index < sizeof(fault_models) / sizeof(fault_models[0]); ++index) {
        struct scan_record record = clean_cut_record();
        record.workload_seed = 9U;
        record.cut_operation_index = 2U;
        record.fault_model = fault_models[index];
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    }
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_write_to_read_only_stream_reports_io_error(void)
{
    const struct scan_record record = clean_cut_record();
    FILE *stream = fopen("/dev/null", "rb");
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR, scan_record_write(stream, &record));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A target that only names itself: the record writer reads nothing else of the target. */
static const struct scan_target counter_target = {.name = "boundary"};
static const struct scan_campaign counter_campaign = {.target = &counter_target, .geometry = {0}};

static void test_write_record_refuses_a_record_count_at_its_limit_before_writing(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL_MESSAGE(stream, "the record cannot be written to a temporary file");
    summary.record_count = UINT64_MAX;
    TEST_ASSERT_EQUAL(SCAN_STATUS_COUNTER_OVERFLOW,
                      scan_write_record(&counter_campaign, stream, UINT64_C(1), 1U,
                                        SCAN_FAULT_CLEAN_CUT, NULL, NULL, NULL, &summary));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, summary.record_count);
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT64(0, (int64_t)ftell(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_write_record_counts_violations_up_to_their_limit(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL_MESSAGE(stream, "the record cannot be written to a temporary file");
    summary.violation_count = UINT64_MAX - 1U;
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK,
                      scan_write_record(&counter_campaign, stream, UINT64_C(1), 1U,
                                        SCAN_FAULT_CLEAN_CUT, NULL, "rule", "details", &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, summary.violation_count);
    TEST_ASSERT_EQUAL(SCAN_STATUS_COUNTER_OVERFLOW,
                      scan_write_record(&counter_campaign, stream, UINT64_C(1), 2U,
                                        SCAN_FAULT_CLEAN_CUT, NULL, "rule", "details", &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, summary.violation_count);
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK,
                      scan_write_record(&counter_campaign, stream, UINT64_C(1), 3U,
                                        SCAN_FAULT_CLEAN_CUT, NULL, NULL, "pass", &summary));
    TEST_ASSERT_EQUAL_UINT64(2U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, summary.violation_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A retry record has the fields of a scan_result record, under the type scan_retry_result. */
static void test_retry_record_has_the_fields_of_a_result_under_its_own_type(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .retry = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A preload record has the fields of a scan_result record, under the type scan_preload_result. */
static void test_preload_record_has_the_fields_of_a_result_under_its_own_type(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .preload = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of a preloaded retry campaign carries the record type scan_preload_retry_result. */
static void test_preload_retry_record_names_both_the_preload_and_the_retry(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\","
        "\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .retry = true,
        .preload = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of a preloaded campaign with resident keys carries the record type
 * scan_resident_preload_result. */
static void test_resident_preload_record_has_its_own_record_type(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_resident_preload_result\","
        "\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .preload = true,
        .resident_keys = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of a preloaded retry campaign with resident keys carries the record type
 * scan_resident_preload_retry_result. */
static void test_resident_preload_retry_record_names_the_residents_and_the_retry(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_resident_preload_retry_result\","
        "\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .retry = true,
        .preload = true,
        .resident_keys = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Resident keys exist only in a preloaded campaign: a record with resident keys and no preload is
 * refused, and it writes no bytes. */
static void test_resident_record_without_preload_is_refused_and_writes_nothing(void)
{
    static const uint32_t choices[] = {1U};
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .resident_keys = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    expect_stream_text(stream, "");
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of a campaign that chooses the completed units carries the record type
 * scan_units_result. */
static void test_units_record_has_its_own_record_type(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_units_result\",\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .units = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of a units retry campaign carries the record type scan_units_retry_result. */
static void test_units_retry_record_names_the_units_and_the_retry(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_units_retry_result\",\"library\":"
        "\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .retry = true,
        .units = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of a preloaded units campaign carries the record type scan_units_preload_result. */
static void test_units_preload_record_names_the_units_and_the_preload(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_units_preload_result\","
        "\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .preload = true,
        .units = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of a preloaded retry units campaign carries the record type
 * scan_units_preload_retry_result. */
static void test_units_preload_retry_record_names_all_three_flags(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_units_preload_retry_result\","
        "\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .retry = true,
        .preload = true,
        .units = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of a preloaded collection campaign carries the record type
 * scan_collection_preload_result. */
static void test_collection_preload_record_has_its_own_record_type(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_collection_preload_result\","
        "\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .preload = true,
        .collection = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of a preloaded retry collection campaign carries the record type
 * scan_collection_preload_retry_result. */
static void test_collection_preload_retry_record_names_the_collection_and_the_retry(void)
{
    static const uint32_t choices[] = {1U};
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_collection_preload_retry_result\","
        "\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":3,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"pass\"}\n";
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .retry = true,
        .preload = true,
        .collection = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Units exclude resident keys and collection: a record that combines them is refused, and writes no
 * bytes. */
static void test_units_with_resident_or_collection_is_refused_without_output(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .preload = true,
        .units = true,
        .resident_keys = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.resident_keys = false;
    record.collection = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    expect_stream_text(stream, "");
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A collection record needs a preload and excludes resident keys: each other form is refused. */
static void test_collection_record_refused_without_preload_or_with_residents(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 3U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = choices,
        .choice_count = 1U,
        .violation_rule = NULL,
        .details = "pass",
        .collection = true,
    };
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.preload = true;
    record.resident_keys = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    expect_stream_text(stream, "");
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_record_escapes_strings_and_writes_choices_in_order);
    RUN_TEST(test_success_record_uses_null_violation_and_empty_choices);
    RUN_TEST(test_every_short_control_character_and_other_controls_are_escaped);
    RUN_TEST(test_valid_utf8_sequences_of_every_length_are_preserved);
    RUN_TEST(test_malformed_utf8_sequences_are_rejected_without_output);
    RUN_TEST(test_structurally_invalid_records_are_rejected_without_output);
    RUN_TEST(test_every_fault_model_has_its_stable_name);
    RUN_TEST(test_write_to_read_only_stream_reports_io_error);
    RUN_TEST(test_write_record_refuses_a_record_count_at_its_limit_before_writing);
    RUN_TEST(test_write_record_counts_violations_up_to_their_limit);
    RUN_TEST(test_retry_record_has_the_fields_of_a_result_under_its_own_type);
    RUN_TEST(test_preload_record_has_the_fields_of_a_result_under_its_own_type);
    RUN_TEST(test_preload_retry_record_names_both_the_preload_and_the_retry);
    RUN_TEST(test_resident_preload_record_has_its_own_record_type);
    RUN_TEST(test_resident_preload_retry_record_names_the_residents_and_the_retry);
    RUN_TEST(test_resident_record_without_preload_is_refused_and_writes_nothing);
    RUN_TEST(test_units_record_has_its_own_record_type);
    RUN_TEST(test_units_retry_record_names_the_units_and_the_retry);
    RUN_TEST(test_units_preload_record_names_the_units_and_the_preload);
    RUN_TEST(test_units_preload_retry_record_names_all_three_flags);
    RUN_TEST(test_collection_preload_record_has_its_own_record_type);
    RUN_TEST(test_collection_preload_retry_record_names_the_collection_and_the_retry);
    RUN_TEST(test_units_with_resident_or_collection_is_refused_without_output);
    RUN_TEST(test_collection_record_refused_without_preload_or_with_residents);
    return UNITY_END();
}
