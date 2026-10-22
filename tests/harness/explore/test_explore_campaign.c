#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <explore/explore.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

static const struct scan_config campaign_config = {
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

/* Counts the occurrences of `needle` in the stream from its start. */
static size_t count_occurrences(FILE *stream, const char *needle)
{
    static char text[1U << 16U];
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t text_length = fread(text, 1U, sizeof(text) - 1U, stream);
    text[text_length] = '\0';

    size_t occurrences = 0U;
    const char *position = text;
    while ((position = strstr(position, needle)) != NULL) {
        ++occurrences;
        position += strlen(needle);
    }
    return occurrences;
}

/* Every program operation of the update gets exactly one explore_result record, and the summary
 * counts those records. */
static void test_campaign_writes_one_record_per_program_target(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 2U, true};
    struct explore_summary summary = {0U, 0U, 0U, 0U};
    uint64_t *indices = NULL;
    size_t program_count = 0U;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_list_program_targets(target, &campaign_config,
                                                                    &indices, &program_count));
    TEST_ASSERT_TRUE(program_count > 0U);
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, explore_run_campaign(target, &campaign_config, &limits, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(program_count, summary.record_count);
    TEST_ASSERT_EQUAL_UINT(program_count,
                           count_occurrences(stream, "\"record_type\":\"explore_result\""));
    TEST_ASSERT_EQUAL_UINT(program_count, count_occurrences(stream, "\n"));
    TEST_ASSERT_TRUE(summary.run_count >= program_count);
    TEST_ASSERT_TRUE(summary.pruned_run_count <= summary.run_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    free(indices);
}

static void test_campaign_rejects_null_arguments(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 2U, true};
    struct explore_summary summary = {0U, 0U, 0U, 0U};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign(target, &campaign_config, &limits, NULL, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign(NULL, &campaign_config, &limits, stream, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign(target, &campaign_config, NULL, stream, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign(target, &campaign_config, &limits, stream, NULL));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_campaign_writes_one_record_per_program_target);
    RUN_TEST(test_campaign_rejects_null_arguments);
    return UNITY_END();
}
