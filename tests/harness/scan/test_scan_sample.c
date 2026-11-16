#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashdb_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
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

/* FlashDB in 16 sectors of 4096 bytes with one-byte units. */
static const struct scan_config flashdb_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

/* The first program operation of the LittleFS update is at cut 33. */
#define LITTLEFS_FIRST_PROGRAM_CUT 33U

/* The details of a case that no oracle rule violated, as the sampler states them. */
#define NO_SAMPLE_VIOLATION_DETAILS "no sample violated an oracle rule"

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
    TEST_ASSERT_EQUAL_UINT(strlen(expected), fread(actual, 1U, sizeof(actual) - 1U, stream));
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
        .details = NO_SAMPLE_VIOLATION_DETAILS,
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

/* Three samples of the first program cut of the LittleFS update, with 2 value changes, under the
 * given model: none violates a rule, so the sample says so and names no rule. */
static void expect_three_samples_without_violation(enum scan_sample_model model)
{
    struct scan_sample_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_sample_cut(littlefs_scan_target(), &littlefs_config,
                                          LITTLEFS_FIRST_PROGRAM_CUT, model, 2U, 3U, &result));
    TEST_ASSERT_EQUAL_UINT64(3U, result.sample_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_sample_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.first_violation_sample);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(NO_SAMPLE_VIOLATION_DETAILS, result.details);
    scan_sample_result_destroy(&result);
}

/* The first program cut of the LittleFS update gives three samples without a violation, under both
 * sampling models. */
static void test_sample_cut_counts_its_samples_under_both_models(void)
{
    expect_three_samples_without_violation(SCAN_SAMPLE_PER_BIT);
    expect_three_samples_without_violation(SCAN_SAMPLE_PER_BYTE);
}

/* Sample 0 of the per-bit model is the eager torn-program case of the same cut: both draw from the
 * random driver seeded with the workload seed plus the cut's offset in the update. FlashDB cut 156
 * at seed 0x20261018 is operation 13 of its update, which starts after 143 operations. The eager
 * case there draws the choices 0, 2, 0, 1, 1, 0 and violates cut_partial_value, as the eager
 * campaign records it, and per-bit sampling with one sample finds the same violation in sample 1.
 */
static void test_first_per_bit_sample_has_the_eager_violation(void)
{
    static const uint32_t eager_choices[6] = {0U, 2U, 0U, 1U, 1U, 0U};
    const struct scan_campaign campaign = {.target = flashdb_scan_target(),
                                           .geometry = flashdb_config.flash_geometry};
    uint64_t offset = 0U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_torn_program_offset(&campaign, flashdb_config.workload_seed, 156U, &offset));
    TEST_ASSERT_EQUAL_UINT64(13U, offset);

    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_random(flashdb_config.workload_seed + 13U, &driver));
    struct scan_replay_result eager = {0};
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_run_torn_program_case(flashdb_scan_target(), &flashdb_config, 156U, driver, &eager));
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(6U, recorded_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(eager_choices, recorded, 6U);
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", eager.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state is neither complete update state", eager.details);

    struct scan_sample_result sample = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_sample_cut(flashdb_scan_target(), &flashdb_config, 156U,
                                          SCAN_SAMPLE_PER_BIT, 0U, 1U, &sample));
    TEST_ASSERT_EQUAL_UINT64(1U, sample.sample_count);
    TEST_ASSERT_EQUAL_UINT64(1U, sample.violating_sample_count);
    TEST_ASSERT_EQUAL_UINT64(1U, sample.first_violation_sample);
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", sample.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state is neither complete update state", sample.details);
    TEST_ASSERT_EQUAL_UINT(6U, sample.choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(eager_choices, sample.choices, 6U);
    scan_sample_result_destroy(&sample);
}

/* The per-bit model tears the bits of each program at the cut, as the eager campaign does. The
 * per-byte model with no value change resolves each deferred byte at its first access, with the
 * settle switch on and one mixed byte allowed. At FlashDB cut 156 with seed 0x20261018, both models
 * draw sample 0 from the same seed. The per-bit sample reaches the eager violation and the per-byte
 * sample does not, so the two models differ at this cut. The sampling result holds no flash image,
 * so the final images are not compared; only the outcomes are. With the settle switch on, the
 * completed program at operation 468 clears the mark of bit 5, so the fourth read draws nothing,
 * and the per-bit sample records five choices. */
static void test_per_byte_zero_value_changes_sample_misses_the_per_bit_violation(void)
{
    static const uint32_t per_bit_choices[5] = {0U, 2U, 0U, 1U, 1U};
    struct scan_config cell_config = flashdb_config;
    cell_config.program_settles_unstable_bits = true;
    cell_config.max_mixed_bytes = 1U;
    struct scan_sample_result per_bit = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_sample_cut(flashdb_scan_target(), &cell_config, 156U,
                                                          SCAN_SAMPLE_PER_BIT, 0U, 1U, &per_bit));
    TEST_ASSERT_EQUAL_UINT64(1U, per_bit.violating_sample_count);
    TEST_ASSERT_EQUAL_UINT64(1U, per_bit.first_violation_sample);
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", per_bit.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state is neither complete update state", per_bit.details);
    TEST_ASSERT_EQUAL_UINT(5U, per_bit.choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(per_bit_choices, per_bit.choices, 5U);
    struct scan_sample_result per_byte = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_sample_cut(flashdb_scan_target(), &cell_config, 156U,
                                                          SCAN_SAMPLE_PER_BYTE, 0U, 1U, &per_byte));
    TEST_ASSERT_EQUAL_UINT64(1U, per_byte.sample_count);
    TEST_ASSERT_EQUAL_UINT64(0U, per_byte.violating_sample_count);
    TEST_ASSERT_EQUAL_UINT64(0U, per_byte.first_violation_sample);
    TEST_ASSERT_NULL(per_byte.violation_rule);
    TEST_ASSERT_EQUAL_STRING("no sample violated an oracle rule", per_byte.details);
    TEST_ASSERT_EQUAL_UINT(0U, per_byte.choice_count);
    scan_sample_result_destroy(&per_bit);
    scan_sample_result_destroy(&per_byte);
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

/* The format function of the LittleFS target, and a count of its calls, which the counting target
 * forwards to it. */
static enum scan_status (*littlefs_format_and_mount)(void *adapter);
static uint32_t sample_format_count;

static enum scan_status counting_sample_format_and_mount(void *adapter)
{
    ++sample_format_count;
    return littlefs_format_and_mount(adapter);
}

/* The four per-byte samples of the first program cut of the LittleFS update share one cut state:
 * the flash is formatted twice, once for the measured trace of the update and once for the state
 * that the samples restore, however many samples are drawn. */
static void test_per_byte_samples_of_one_cut_format_the_flash_twice(void)
{
    struct scan_target counting = *littlefs_scan_target();
    littlefs_format_and_mount = counting.format_and_mount;
    counting.format_and_mount = counting_sample_format_and_mount;
    sample_format_count = 0U;
    struct scan_sample_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_sample_cut(&counting, &littlefs_config, LITTLEFS_FIRST_PROGRAM_CUT,
                                          SCAN_SAMPLE_PER_BYTE, 2U, 4U, &result));
    TEST_ASSERT_EQUAL_UINT64(4U, result.sample_count);
    TEST_ASSERT_EQUAL_UINT32(2U, sample_format_count);
    scan_sample_result_destroy(&result);
}

/* The eager per-bit case at cut 156 applies the settle switch of its config to the completed
 * program at operation 468, which requests bit 5 as 0 on the unstable byte 16. The mark goes, so
 * the fourth read draws nothing, and the case records five choices, not six. */
static void test_eager_per_bit_case_with_settling_config_clears_the_mark_at_operation_468(void)
{
    static const uint32_t settled_choices[5] = {0U, 2U, 0U, 1U, 1U};
    struct scan_config settling_config = flashdb_config;
    settling_config.program_settles_unstable_bits = true;
    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_random(flashdb_config.workload_seed + 13U, &driver));
    struct scan_replay_result eager = {0};
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_run_torn_program_case(flashdb_scan_target(), &settling_config, 156U, driver, &eager));
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(5U, recorded_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(settled_choices, recorded, 5U);
    choice_driver_destroy(driver);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_eager_per_bit_case_with_settling_config_clears_the_mark_at_operation_468);
    RUN_TEST(test_per_byte_samples_of_one_cut_format_the_flash_twice);
    RUN_TEST(test_sample_record_with_a_violation_names_the_first_violating_sample);
    RUN_TEST(test_sample_record_without_a_violation_writes_null_and_no_choices);
    RUN_TEST(test_invalid_sample_records_write_no_bytes);
    RUN_TEST(test_sample_cut_refuses_invalid_arguments);
    RUN_TEST(test_sample_cut_counts_its_samples_under_both_models);
    RUN_TEST(test_first_per_bit_sample_has_the_eager_violation);
    RUN_TEST(test_per_byte_zero_value_changes_sample_misses_the_per_bit_violation);
    RUN_TEST(test_torn_program_case_refuses_invalid_arguments);
    RUN_TEST(test_sample_result_destroy_accepts_a_result_without_choices);
    return UNITY_END();
}
