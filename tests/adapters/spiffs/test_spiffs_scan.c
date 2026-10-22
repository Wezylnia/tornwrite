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
    if (size < 0L || (size_t)size >= sizeof(buffer)) {
        TEST_FAIL_MESSAGE("the stream does not fit the buffer");
    }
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

/* Pins the campaign result for seed 0x20261018: every cut leaves the old value or the new one, and
 * the one violation is a failed write probe. The update makes 73 flash operations, which give 146
 * clean cuts; with 6 torn programs, one weak-sector case and one nested recovery case that makes
 * 154 records. The count follows the number of flash operations in a put, so a change in the
 * adapter's put or in the flash model updates it on purpose. */
static void test_campaign_finds_only_a_failed_write_probe(void)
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
    const size_t not_writable =
        count_occurrences(output, "\"violation_rule\":\"recovery_not_writable\"");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(154U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(0U, partial_value);
    TEST_ASSERT_EQUAL_UINT(0U, execution_failed);
    TEST_ASSERT_EQUAL_UINT(1U, not_writable);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_spiffs);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_campaign_finds_only_a_failed_write_probe);
    return UNITY_END();
}
