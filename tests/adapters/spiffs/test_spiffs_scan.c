#include <stdint.h>
#include <stdio.h>

#include <flashsim/flashsim.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <spiffs_kv/scan_target.h>
#include <unity.h>

#include "scan_internal.h"
#include "stream_checks.h"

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
    const unsigned long partial_value =
        stream_count_lines_with_field(output, "violation_rule", "\"cut_partial_value\"");
    const unsigned long execution_failed =
        stream_count_lines_with_field(output, "violation_rule", "\"oracle_execution_failed\"");
    const unsigned long not_writable =
        stream_count_lines_with_field(output, "violation_rule", "\"recovery_not_writable\"");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(154U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(0U, partial_value);
    TEST_ASSERT_EQUAL_UINT(0U, execution_failed);
    TEST_ASSERT_EQUAL_UINT(1U, not_writable);
}

/* Checks the number-th operation of the trace, counted from 1, against its kind, address and
 * length. */
static void expect_trace_operation(const struct scan_update_trace *trace, size_t number,
                                   enum fsim_trace_operation kind, uint64_t address_bytes,
                                   uint64_t length_bytes)
{
    const struct scan_update_operation *operation = &trace->operations[number - 1U];
    TEST_ASSERT_EQUAL_INT(kind, operation->kind);
    TEST_ASSERT_EQUAL_UINT64(address_bytes, operation->address_bytes);
    TEST_ASSERT_EQUAL_UINT64(length_bytes, operation->length_bytes);
}

/* Plans the preload of seed 0x20261018 on the flash of this file, with resident keys, and measures
 * the update after the planned filler puts. The caller frees the operations of the trace. */
static struct scan_update_trace measure_resident_update(uint32_t *filler_put_count_out)
{
    const struct fsim_geometry layout = {.sector_size_bytes = 4096U,
                                         .sector_count = 16U,
                                         .read_unit_bytes = 1U,
                                         .program_unit_bytes = 1U};
    const struct scan_config config = {.flash_geometry = layout,
                                       .workload_seed = UINT64_C(0x20261018),
                                       .preload_before_update = true,
                                       .resident_keys = true};
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(spiffs_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    *filler_put_count_out = plan.filler_put_count;
    const struct scan_campaign campaign = {.target = spiffs_scan_target(),
                                           .geometry = layout,
                                           .filler_put_count = plan.filler_put_count,
                                           .preload_before_update = true,
                                           .resident_keys = true};
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, UINT64_C(0x20261018), &trace));
    return trace;
}

/* With resident keys the plan of seed 0x20261018 is reached with 77 filler puts, and its first
 * erase lies in a sector that holds a resident when the update begins. */
static void test_resident_preload_plan_of_spiffs_is_reached_with_77_filler_puts(void)
{
    uint32_t filler_put_count = 0U;
    struct scan_update_trace trace = measure_resident_update(&filler_put_count);

    TEST_ASSERT_EQUAL_UINT32(77U, filler_put_count);
    TEST_ASSERT_TRUE(trace.first_erase_resident);
    free(trace.operations);
}

/* The victim of the first reclaim of the resident update is block 1, at byte 4096. Before it is
 * erased (operation 164), the update copies two of its pages into block 12: page 2 at byte 49664,
 * programmed in four 64-byte units (operations 144 to 150), and page 3 at byte 49920 (operation
 * 156). The copies are of the residents that block 1 holds, which no other put rewrites. */
static void test_resident_reclaim_copies_its_residents_before_erasing_its_victim(void)
{
    uint32_t filler_put_count = 0U;
    struct scan_update_trace trace = measure_resident_update(&filler_put_count);

    TEST_ASSERT_EQUAL_UINT64(6718U, trace.base_operation_count);
    TEST_ASSERT_EQUAL_size_t(173U, trace.count);
    expect_trace_operation(&trace, 144U, FSIM_TRACE_OPERATION_PROGRAM, 49664U, 64U);
    expect_trace_operation(&trace, 146U, FSIM_TRACE_OPERATION_PROGRAM, 49728U, 64U);
    expect_trace_operation(&trace, 148U, FSIM_TRACE_OPERATION_PROGRAM, 49792U, 64U);
    expect_trace_operation(&trace, 150U, FSIM_TRACE_OPERATION_PROGRAM, 49856U, 64U);
    expect_trace_operation(&trace, 156U, FSIM_TRACE_OPERATION_PROGRAM, 49920U, 256U);
    expect_trace_operation(&trace, 164U, FSIM_TRACE_OPERATION_ERASE, 4096U, 4096U);
    free(trace.operations);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_spiffs);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_campaign_finds_only_a_failed_write_probe);
    RUN_TEST(test_resident_preload_plan_of_spiffs_is_reached_with_77_filler_puts);
    RUN_TEST(test_resident_reclaim_copies_its_residents_before_erasing_its_victim);
    return UNITY_END();
}
