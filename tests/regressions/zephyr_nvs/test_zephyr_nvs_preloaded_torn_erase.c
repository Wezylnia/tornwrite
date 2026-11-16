#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>

#include "scan_internal.h"

/* Replays the torn erase at operation 20692 of the Zephyr NVS update after the
 * plain preload of seed 0x20261018 on the 16x4096-prog1 flash. The preload and
 * the update differ between trees.
 *
 * On zephyr-at-50ed105d, which holds the fix of zephyr#26407 and predates the
 * fix of zephyr#34722, the update starts after 14873 operations and has 5821,
 * so the cut is its operation 5819, an erase of sector 0 that ends a garbage
 * collection. The build of that tree defines ZEPHYR_NVS_PRE_FIX_TREE, and the
 * test asserts cut_partial_value: the mount erases the sector that holds the
 * copy, and the restarted collection erases the source. This is the mechanism
 * of zephyr#34722, whose fix adds the GC-done ATE. So on that tree the test is
 * a post-fix control for zephyr#26407 and a reproduction of the mechanism of
 * zephyr#34722.
 *
 * On the pinned tree the update starts after 1647 operations and has 305, of
 * which one is an erase. The test runs the torn erase of that operation and
 * asserts that it reports no violation. */

#define CUT_OPERATION_INDEX 20692U

static const struct scan_config config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
};

#ifdef ZEPHYR_NVS_PRE_FIX_TREE
#define BASE_OPERATION_COUNT     14873U
#define UPDATE_OPERATION_COUNT   5821U
#define CUT_OFFSET               5819U
#define EXPECTED_VIOLATION_COUNT 1U
#define EXPECTED_RECORD_TAIL                                                                       \
    "\"violation_rule\":\"cut_partial_value\",\"details\":\"recovered state is "                   \
    "neither complete "                                                                            \
    "update state\"}\n"
#else
#define BASE_OPERATION_COUNT   1647U
#define UPDATE_OPERATION_COUNT 305U
#define CUT_OFFSET             19045U
#define PINNED_ERASE_COUNT     1U
#endif

void setUp(void)
{
}

void tearDown(void)
{
}

/* Returns the campaign of `target` for the seed with the plain preload: its
 * filler count is the count that scan_plan_preload finds, which must be
 * reached. */
static struct scan_campaign preloaded_campaign(const struct scan_target *target)
{
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    return (struct scan_campaign){
        .target = target,
        .geometry = config.flash_geometry,
        .filler_put_count = plan.filler_put_count,
        .preload_before_update = true,
    };
}

#ifdef ZEPHYR_NVS_PRE_FIX_TREE
/* The start of the one record of the replay: the seed, the cut and the fault
 * model. Its choice sequence follows and is not compared here. */
#define EXPECTED_RECORD_HEAD                                                                       \
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":"                   \
    "\"zephyr_nvs\","                                                                              \
    "\"workload_seed\":539365400,\"cut_operation_index\":20692,\"fault_model\":"                   \
    "\"torn_erase\","                                                                              \
    "\"choice_sequence\":["

/* Reads `length` bytes of `stream` from `position` into `text`, which the
 * caller sizes, and ends the text with a null byte. */
static void read_stream_bytes(FILE *stream, long position, int origin, char *text, size_t length)
{
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, position, origin));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)length, (uint64_t)fread(text, 1U, length, stream));
    text[length] = '\0';
}

/* Replays the torn erase at the cut and asserts the one record it writes: the
 * record names the seed, the cut and the fault model, ends with the outcome of
 * the pre-fix tree, and the summary counts it. */
static void replay_torn_erase_at_the_cut(const struct scan_campaign *campaign, size_t sector)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    struct scan_summary summary = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_torn_erase_target(campaign, stream, config.workload_seed, CUT_OFFSET,
                                                 sector, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(EXPECTED_VIOLATION_COUNT, summary.violation_count);

    char head[sizeof(EXPECTED_RECORD_HEAD)];
    read_stream_bytes(stream, 0L, SEEK_SET, head, strlen(EXPECTED_RECORD_HEAD));
    TEST_ASSERT_EQUAL_STRING(EXPECTED_RECORD_HEAD, head);
    char tail[sizeof(EXPECTED_RECORD_TAIL)];
    read_stream_bytes(stream, -(long)strlen(EXPECTED_RECORD_TAIL), SEEK_END, tail,
                      strlen(EXPECTED_RECORD_TAIL));
    TEST_ASSERT_EQUAL_STRING(EXPECTED_RECORD_TAIL, tail);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}
#endif

#ifndef ZEPHYR_NVS_PRE_FIX_TREE
/* Runs the torn erase of every erase operation of the update, and asserts the
 * number of erase operations, the number of torn erase cases and the number of
 * violations. Each erase operation gets one torn erase case, and none of them
 * reports a violation on the pinned tree. */
static void run_torn_erase_of_each_erase(const struct scan_campaign *campaign,
                                         const struct scan_update_trace *trace)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    struct scan_summary summary = {0};
    uint64_t erase_count = 0U;
    for (uint64_t offset = 1U; offset <= trace->count; ++offset) {
        const struct scan_update_operation *operation = &trace->operations[offset - 1U];
        if (operation->kind != FSIM_TRACE_OPERATION_ERASE) {
            continue;
        }
        ++erase_count;
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                              scan_torn_erase_target(campaign, stream, config.workload_seed, offset,
                                                     scan_operation_sector(campaign, operation),
                                                     &summary));
    }
    TEST_ASSERT_EQUAL_UINT64(PINNED_ERASE_COUNT, erase_count);
    TEST_ASSERT_EQUAL_UINT64(PINNED_ERASE_COUNT, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}
#endif

/* Measures the update of the seed after the plain preload and places the cut in
 * it. On the pre-fix tree the cut is an erase, and the torn erase there is
 * replayed. On the pinned tree the torn erase of every erase operation of the
 * update is run. */
static void test_cut_20692_is_the_recorded_operation_of_this_tree(void)
{
    const struct scan_target *target = zephyr_nvs_scan_target();
    struct scan_campaign campaign = preloaded_campaign(target);
    struct scan_update_trace trace = {
        .operations = NULL, .count = 0U, .capacity = 0U, .growth_failed = false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, config.workload_seed, &trace));
    TEST_ASSERT_EQUAL_UINT64(BASE_OPERATION_COUNT, trace.base_operation_count);
    TEST_ASSERT_EQUAL_UINT64(UPDATE_OPERATION_COUNT, trace.count);
    TEST_ASSERT_EQUAL_UINT64(CUT_OFFSET, CUT_OPERATION_INDEX - trace.base_operation_count);

#ifdef ZEPHYR_NVS_PRE_FIX_TREE
    const struct scan_update_operation *operation = &trace.operations[CUT_OFFSET - 1U];
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, operation->kind);
    const size_t sector = scan_operation_sector(&campaign, operation);
    free(trace.operations);
    replay_torn_erase_at_the_cut(&campaign, sector);
#else
    run_torn_erase_of_each_erase(&campaign, &trace);
    free(trace.operations);
#endif
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cut_20692_is_the_recorded_operation_of_this_tree);
    return UNITY_END();
}
