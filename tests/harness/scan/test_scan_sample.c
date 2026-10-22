#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/replay.h>
#include <scan/sample.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"

/* Statuses that no test returns: NO_MEMORY, which comes only from an allocation that the tests
 * reach through no hook; DEVICE_ERROR, which the simulator does not produce for a valid sample. The
 * refusal of a preloaded configuration whose plan is not reached is not reached by any test. */

/* LittleFS in 8 sectors of 256 bytes with 16-byte read and program units. */
static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Writes `record` to a temporary stream and checks that the line is `expected`. */
static void expect_record_text(const struct scan_sample_record *record, const char *expected)
{
    char actual[512] = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_sample_record_write(stream, record));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_TRUE(fread(actual, 1U, sizeof(actual) - 1U, stream) > 0U);
    TEST_ASSERT_EQUAL_STRING(expected, actual);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A sampled cut that a rule violated writes the first violating sample's rule and choices. */
static void test_sample_record_with_a_violation_names_the_first_violating_sample(void)
{
    uint32_t choices[] = {3U, 0U};
    const struct scan_sample_result result = {
        .sample_count = 4U,
        .violating_sample_count = 1U,
        .first_violation_sample = 2U,
        .violation_rule = "ghost_value",
        .details = "x",
        .choices = choices,
        .choice_count = 2U,
    };
    const struct scan_sample_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 9U,
        .model = SCAN_SAMPLE_PER_BIT,
        .max_value_changes = 2U,
        .result = &result,
    };

    expect_record_text(&record,
                       "{\"schema_version\":1,\"record_type\":\"sample_result\","
                       "\"library\":\"littlefs\",\"workload_seed\":7,\"cut_operation_index\":9,"
                       "\"model\":\"per-bit\",\"max_value_changes\":2,\"sample_count\":4,"
                       "\"violating_sample_count\":1,\"first_violation_sample\":2,"
                       "\"violation_rule\":\"ghost_value\",\"details\":\"x\","
                       "\"choice_sequence\":[3,0]}\n");
}

/* A sampled cut that no sample violated writes null for the rule and an empty choice sequence. */
static void test_sample_record_without_a_violation_writes_null_and_no_choices(void)
{
    const struct scan_sample_result result = {
        .sample_count = 2U,
        .details = "no sample violated an oracle rule",
    };
    const struct scan_sample_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 9U,
        .model = SCAN_SAMPLE_PER_BYTE,
        .max_value_changes = 1U,
        .result = &result,
    };

    expect_record_text(&record,
                       "{\"schema_version\":1,\"record_type\":\"sample_result\","
                       "\"library\":\"littlefs\",\"workload_seed\":7,\"cut_operation_index\":9,"
                       "\"model\":\"per-byte\",\"max_value_changes\":1,\"sample_count\":2,"
                       "\"violating_sample_count\":0,\"first_violation_sample\":0,"
                       "\"violation_rule\":null,\"details\":\"no sample violated an oracle rule\","
                       "\"choice_sequence\":[]}\n");
}

/* A record with an unknown model, or with no result, writes no bytes. */
static void test_invalid_sample_records_write_no_bytes(void)
{
    const struct scan_sample_result result = {.details = "x"};
    const struct scan_sample_record bad_model = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 9U,
        /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
        .model = (enum scan_sample_model)5,
        .result = &result,
    };
    const struct scan_sample_record no_result = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 9U,
        .model = SCAN_SAMPLE_PER_BIT,
        .result = NULL,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_sample_record_write(stream, &bad_model));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_sample_record_write(stream, &no_result));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_UINT64(0U, (uint64_t)ftell(stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Sampling refuses null arguments, a zero sample count, a model that is neither of the two, and an
 * index that is not a program operation of the update. Index 1 comes before the update's first
 * operation, so it is not one of them. */
static void test_sample_cut_refuses_invalid_arguments(void)
{
    struct scan_sample_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_sample_cut(NULL, &littlefs_config, 9U, SCAN_SAMPLE_PER_BIT, 2U, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_sample_cut(littlefs_scan_target(), &littlefs_config, 9U,
                                          SCAN_SAMPLE_PER_BIT, 2U, 0U, &result));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_sample_cut(littlefs_scan_target(), &littlefs_config, 9U,
                        /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
                        (enum scan_sample_model)5, 2U, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_sample_cut(littlefs_scan_target(), &littlefs_config, 1U,
                                          SCAN_SAMPLE_PER_BIT, 2U, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_sample_cut(littlefs_scan_target(), &littlefs_config, 9U,
                                          SCAN_SAMPLE_PER_BIT, 2U, 1U, NULL));
}

/* Samples the cut with `model`, three samples in all, and checks the counts. Without a violation,
 * the details say so and the rule is NULL; with one, the first violating sample is within the
 * count. */
static void expect_sample_counts(uint64_t cut, enum scan_sample_model model)
{
    struct scan_sample_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_sample_cut(littlefs_scan_target(), &littlefs_config,
                                                          cut, model, 2U, 3U, &result));
    TEST_ASSERT_EQUAL_UINT64(3U, result.sample_count);
    TEST_ASSERT_TRUE(result.violating_sample_count <= 3U);
    if (result.violation_rule == NULL) {
        TEST_ASSERT_EQUAL_UINT64(0U, result.violating_sample_count);
        TEST_ASSERT_EQUAL_UINT64(0U, result.first_violation_sample);
        TEST_ASSERT_EQUAL_STRING("no sample violated an oracle rule", result.details);
    } else {
        TEST_ASSERT_TRUE(result.first_violation_sample >= 1U);
        TEST_ASSERT_TRUE(result.first_violation_sample <= 3U);
    }
    scan_sample_result_destroy(&result);
}

/* Samples of a program cut of the update stay within the sample count under both models. */
static void test_sample_cut_counts_its_samples_under_both_models(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &littlefs_config, &indices, &count));
    TEST_ASSERT_TRUE(count > 0U);
    const uint64_t cut = indices[0];
    free(indices);

    expect_sample_counts(cut, SCAN_SAMPLE_PER_BIT);
    expect_sample_counts(cut, SCAN_SAMPLE_PER_BYTE);
}

/* Sample 0 of the per-bit model is the eager torn-program case: it draws from the random driver
 * that the campaign seeds with the workload seed plus the operation's offset. A run with that
 * driver gives the same violated rule. */
static void test_first_per_bit_sample_is_the_eager_torn_program_case(void)
{
    const struct scan_campaign campaign = {.target = littlefs_scan_target(),
                                           .geometry = littlefs_config.flash_geometry};
    uint64_t *indices = NULL;
    size_t count = 0U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &littlefs_config, &indices, &count));
    TEST_ASSERT_TRUE(count > 0U);
    const uint64_t cut = indices[0];
    free(indices);
    uint64_t offset = 0U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_torn_program_offset(&campaign, littlefs_config.workload_seed, cut, &offset));
    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_random(littlefs_config.workload_seed + offset, &driver));
    struct scan_replay_result replay = {0};
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_run_torn_program_case(littlefs_scan_target(), &littlefs_config, cut, driver, &replay));
    choice_driver_destroy(driver);

    struct scan_sample_result sample = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_sample_cut(littlefs_scan_target(), &littlefs_config, cut,
                                          SCAN_SAMPLE_PER_BIT, 0U, 1U, &sample));
    TEST_ASSERT_EQUAL_UINT64((replay.violation_rule != NULL) ? 1U : 0U,
                             sample.violating_sample_count);
    if (replay.violation_rule != NULL) {
        TEST_ASSERT_EQUAL_STRING(replay.violation_rule, sample.violation_rule);
    }
    scan_sample_result_destroy(&sample);
}

/* A torn-program run refuses null arguments and an index that is not a program operation. */
static void test_torn_program_case_refuses_invalid_arguments(void)
{
    struct scan_replay_result result = {0};
    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(1U, &driver));

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_torn_program_case(NULL, &littlefs_config, 9U, driver, &result));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_torn_program_case(littlefs_scan_target(), &littlefs_config, 1U, driver, &result));
    choice_driver_destroy(driver);
}

/* A result that holds no choices is released without a free of its own. */
static void test_sample_result_destroy_accepts_a_result_without_choices(void)
{
    struct scan_sample_result result = {0};
    scan_sample_result_destroy(&result);
    scan_sample_result_destroy(NULL);
    TEST_ASSERT_NULL(result.choices);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sample_record_with_a_violation_names_the_first_violating_sample);
    RUN_TEST(test_sample_record_without_a_violation_writes_null_and_no_choices);
    RUN_TEST(test_invalid_sample_records_write_no_bytes);
    RUN_TEST(test_sample_cut_refuses_invalid_arguments);
    RUN_TEST(test_sample_cut_counts_its_samples_under_both_models);
    RUN_TEST(test_first_per_bit_sample_is_the_eager_torn_program_case);
    RUN_TEST(test_torn_program_case_refuses_invalid_arguments);
    RUN_TEST(test_sample_result_destroy_accepts_a_result_without_choices);
    return UNITY_END();
}
