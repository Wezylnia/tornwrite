#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashsim/flashsim.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <spiffs_kv/scan_target.h>
#include <unity.h>

/* Returns how many times `needle` occurs in the whole stream. The stream must fit the buffer, which
 * the test asserts, so no record can be missed by truncation. */
static size_t count_occurrences(FILE *stream, const char *needle)
{
    static char buffer[1U << 23];
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    const long size = ftell(stream);
    TEST_ASSERT_TRUE(size >= 0L && (size_t)size < sizeof(buffer));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t length = fread(buffer, 1U, (size_t)size, stream);
    TEST_ASSERT_EQUAL_UINT(length, (size_t)size);
    buffer[length] = '\0';
    size_t occurrences = 0U;
    for (const char *found = strstr(buffer, needle); found != NULL;
         found = strstr(found + strlen(needle), needle)) {
        ++occurrences;
    }
    return occurrences;
}

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_scan_target_is_named_spiffs(void)
{
    TEST_ASSERT_EQUAL_STRING("spiffs", spiffs_scan_target()->name);
}

static void test_scan_target_supports_only_the_flash_layout(void)
{
    const struct scan_target *target = spiffs_scan_target();
    const struct fsim_geometry supported_layout = {.sector_size_bytes = 4096U,
                                                   .sector_count = 16U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 1U};
    const struct fsim_geometry other_sector_count = {.sector_size_bytes = 4096U,
                                                     .sector_count = 8U,
                                                     .read_unit_bytes = 1U,
                                                     .program_unit_bytes = 1U};
    const struct fsim_geometry word_program = {.sector_size_bytes = 4096U,
                                               .sector_count = 16U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = 16U};
    TEST_ASSERT_TRUE(target->supports_geometry(&supported_layout));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_count));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program));
}

/* Characterizes the known behavior for seed 0x20261018. The adapter's put opens the file with
 * truncation, which deletes the old value before the new one is written, so a cut in between
 * leaves no complete value. Both rules below come from that window. The counts change only when the
 * adapter's put or the flash model changes; such a change must update this test on purpose. */
static void test_campaign_reports_the_known_put_window_violations(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 4096U,
                           .sector_count = 16U,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = UINT64_C(0x20261018),
    };
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status =
        scan_run_campaign(spiffs_scan_target(), &config, output, &summary);
    const size_t partial_value =
        count_occurrences(output, "\"violation_rule\":\"cut_partial_value\"");
    const size_t execution_failed =
        count_occurrences(output, "\"violation_rule\":\"oracle_execution_failed\"");
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(55U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(34U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(20U, partial_value);
    TEST_ASSERT_EQUAL_UINT(14U, execution_failed);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_spiffs);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_campaign_reports_the_known_put_window_violations);
    return UNITY_END();
}
