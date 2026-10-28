#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"
#include "stream_checks.h"

/* Statuses that no test returns: NO_MEMORY, which comes only from an allocation that the tests
 * reach through no hook. A preload whose plan is not reached is not tested: no geometry of the
 * repository's tests is known to make an update without an erase within the cap, so that branch
 * is measured in the comparison runs instead. */

/* LittleFS in 8 sectors of 256 bytes with 16-byte read and program units. Its update erases a
 * sector, so the preload of this geometry needs no filler put. */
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

/* The start of every record of a preloaded campaign, and of a preloaded retry campaign, up to the
 * library name. */
#define PRELOAD_RECORD_PREFIX "{\"schema_version\":1,\"record_type\":\"scan_preload_result\","
#define PRELOAD_RETRY_RECORD_PREFIX                                                                \
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\","

/* Runs the LittleFS campaign of `config` into a new stream, which the caller closes. */
static FILE *run_campaign_into_stream(const struct scan_config *config,
                                      struct scan_summary *summary_out)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(littlefs_scan_target(), config, stream, summary_out));
    return stream;
}

/* Without the switch the plan is reached with no filler puts, and the plan does not measure. */
static void test_plan_without_the_preload_is_reached_with_no_filler_puts(void)
{
    struct scan_preload_plan plan = {false, 1U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(littlefs_scan_target(), &littlefs_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(0U, plan.filler_put_count);
}

/* The LittleFS update already erases a sector in this geometry, so the smallest count is zero. */
static void test_plan_of_littlefs_needs_no_filler_puts_because_its_update_erases(void)
{
    struct scan_config config = littlefs_config;
    struct scan_preload_plan plan = {false, 1U};
    config.preload_before_update = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(littlefs_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(0U, plan.filler_put_count);
}

/* Resident keys exist only in a preloaded campaign, so a plan that asks for them without the
 * preload is refused. */
static void test_plan_refuses_resident_keys_without_the_preload(void)
{
    struct scan_config config = littlefs_config;
    struct scan_preload_plan plan = {false, 0U};
    config.resident_keys = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(littlefs_scan_target(), &config, &plan));
}

/* The plan refuses null arguments and writes nothing for them. */
static void test_plan_refuses_null_arguments(void)
{
    struct scan_preload_plan plan = {false, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(NULL, &littlefs_config, &plan));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(littlefs_scan_target(), NULL, &plan));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(littlefs_scan_target(), &littlefs_config, NULL));
}

/* With the preload on, a geometry the target rejects is refused, since the plan measures it. */
static void test_plan_refuses_a_geometry_the_target_rejects_when_preloaded(void)
{
    struct scan_config config = littlefs_config;
    struct scan_preload_plan plan = {false, 0U};
    config.preload_before_update = true;
    config.flash_geometry.sector_count = 1U;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(littlefs_scan_target(), &config, &plan));
}

/* Checks the counts of a LittleFS campaign of this layout without the retry. Its update makes 188
 * flash operations, 3 of them programs and 1 an erase. Each operation is cut cleanly before and
 * after it, 376 cases; each program and the erase gets a torn case; a weak-sector case and a nested
 * recovery case follow: 376 + 3 + 1 + 1 + 1 = 382 records, none of them a violation. */
static void assert_campaign_counts(const struct scan_summary *summary)
{
    TEST_ASSERT_EQUAL_UINT64(382U, summary->record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary->violation_count);
    TEST_ASSERT_EQUAL_UINT64(188U, summary->flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT64(376U, summary->clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(3U, summary->torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->nested_recovery_cases);
}

/* LittleFS in this layout erases a sector in its update with no filler put, so the plan has none,
 * and the preloaded campaign runs the cases of the plain campaign. Every line of the preloaded
 * campaign is a scan_preload_result record. */
static void test_preload_without_filler_puts_runs_the_same_cases(void)
{
    struct scan_config preloaded = littlefs_config;
    preloaded.preload_before_update = true;
    struct scan_summary plain_summary = {0};
    struct scan_summary preload_summary = {0};
    FILE *plain = run_campaign_into_stream(&littlefs_config, &plain_summary);
    FILE *preload = run_campaign_into_stream(&preloaded, &preload_summary);

    TEST_ASSERT_FALSE(preload_summary.preload_not_reached);
    assert_campaign_counts(&plain_summary);
    assert_campaign_counts(&preload_summary);
    TEST_ASSERT_EQUAL_UINT64(382U, stream_count_lines(preload));
    TEST_ASSERT_EQUAL_UINT64(382U, stream_count_lines_with_prefix(preload, PRELOAD_RECORD_PREFIX));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(plain));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(preload));
}

/* A preloaded retry campaign writes scan_preload_retry_result records. Like a retry campaign, it
 * runs no weak-sector and no nested recovery case, so it has the 376 clean cuts, the 3 torn
 * programs and the torn erase: 380 records. */
static void test_preloaded_retry_campaign_writes_its_own_record_type(void)
{
    struct scan_config config = littlefs_config;
    struct scan_summary summary = {0};
    config.retry_interrupted_update = true;
    config.preload_before_update = true;
    FILE *stream = run_campaign_into_stream(&config, &summary);

    TEST_ASSERT_EQUAL_UINT64(380U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(380U, stream_count_lines(stream));
    TEST_ASSERT_EQUAL_UINT64(380U,
                             stream_count_lines_with_prefix(stream, PRELOAD_RETRY_RECORD_PREFIX));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A clean cut before the first operation of the update, after three filler puts. The recovered
 * store holds the old value and the filler key's third generation, as the models expect, and the
 * second cold mount holds the same two keys, so the case records no violation. */
static void test_clean_cut_after_filler_puts_passes_the_mount_comparison(void)
{
    const struct scan_campaign campaign = {.target = littlefs_scan_target(),
                                           .geometry = littlefs_config.flash_geometry,
                                           .filler_put_count = 3U,
                                           .preload_before_update = true};
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_clean_target(&campaign, stream, littlefs_config.workload_seed, 1U, 0U, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    /* Pinned record of seed 0x20261018: a clean cut at operation 634 with choice 0, which recovers
     * to a state that matches a complete update, so no violation is recorded. */
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":"
                       "\"littlefs\",\"workload_seed\":539365400,\"cut_operation_index\":634,"
                       "\"fault_model\":\"clean_cut\",\"choice_sequence\":[0],\"violation_rule\":"
                       "null,\"details\":\"recovered state matches a complete update state\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clean_cut_after_filler_puts_passes_the_mount_comparison);
    RUN_TEST(test_plan_without_the_preload_is_reached_with_no_filler_puts);
    RUN_TEST(test_plan_of_littlefs_needs_no_filler_puts_because_its_update_erases);
    RUN_TEST(test_plan_refuses_resident_keys_without_the_preload);
    RUN_TEST(test_plan_refuses_null_arguments);
    RUN_TEST(test_plan_refuses_a_geometry_the_target_rejects_when_preloaded);
    RUN_TEST(test_preload_without_filler_puts_runs_the_same_cases);
    RUN_TEST(test_preloaded_retry_campaign_writes_its_own_record_type);
    return UNITY_END();
}
