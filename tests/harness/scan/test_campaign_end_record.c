#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <scan/record.h>
#include <unity.h>

#include "stream_checks.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* A closing record writes one line with its library, its seed and its two counts, in schema
 * version 2. */
static void test_campaign_end_record_writes_its_counts_as_one_line(void)
{
    const struct scan_campaign_end_record record = {
        .library = "littlefs",
        .workload_seed = UINT64_C(0x20261018),
        .record_count = 382U,
        .violation_count = 0U,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_campaign_end_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"scan_campaign_end\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"record_count\":382,\"violation_count\":0}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A closing record of a campaign with violations writes the violation count that the campaign
 * reports. */
static void test_campaign_end_record_writes_the_violation_count_of_the_campaign(void)
{
    const struct scan_campaign_end_record record = {
        .library = "flashkv",
        .workload_seed = UINT64_C(0x20261018),
        .record_count = 14U,
        .violation_count = 2U,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_campaign_end_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"scan_campaign_end\",\"library\":\"flashkv\","
        "\"workload_seed\":539365400,\"record_count\":14,\"violation_count\":2}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A closing record without a library, or written to no stream, is refused and writes no bytes. */
static void test_campaign_end_record_refuses_a_missing_library_and_writes_nothing(void)
{
    const struct scan_campaign_end_record record = {
        .library = NULL,
        .workload_seed = UINT64_C(0x20261018),
        .record_count = 0U,
        .violation_count = 0U,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_campaign_end_write(stream, &record));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_campaign_end_write(NULL, &record));
    expect_stream_text(stream, "");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_campaign_end_record_writes_its_counts_as_one_line);
    RUN_TEST(test_campaign_end_record_writes_the_violation_count_of_the_campaign);
    RUN_TEST(test_campaign_end_record_refuses_a_missing_library_and_writes_nothing);
    return UNITY_END();
}
