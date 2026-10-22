#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <flashdb_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* Returns true when the whole stream contains `needle`. The stream must fit the buffer, which
 * the test asserts, so no record can be missed by truncation. A weak-sector record carries every
 * replay choice and reaches about one megabyte. */
static bool stream_contains(FILE *stream, const char *needle)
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
    return strstr(buffer, needle) != NULL;
}

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_scan_target_is_named_flashdb(void)
{
    TEST_ASSERT_EQUAL_STRING("flashdb", flashdb_scan_target()->name);
}

static void test_scan_target_supports_only_the_flash_layout(void)
{
    const struct scan_target *target = flashdb_scan_target();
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

/* The campaign for seed 0x20261018 has exactly two violations: the recovery loss recorded in
 * tests/regressions/flashdb, and the weak-sector case, whose committed-state check fails after
 * FlashDB accepted the update. Any other violation, including a harness-level one, fails the
 * test. */
static void test_campaign_reports_the_recovery_loss_and_the_weak_sector_loss(void)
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
        scan_run_campaign(flashdb_scan_target(), &config, output, &summary);
    const bool recovery_loss = stream_contains(output, "\"violation_rule\":\"cut_partial_value\"");
    const bool weak_sector_loss =
        stream_contains(output, "\"violation_rule\":\"confirmed_write_missing\",\"details\":"
                                "\"committed update differs from the expected state\"");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.violation_count);
    TEST_ASSERT_TRUE(recovery_loss);
    TEST_ASSERT_TRUE(weak_sector_loss);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_flashdb);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_campaign_reports_the_recovery_loss_and_the_weak_sector_loss);
    return UNITY_END();
}
