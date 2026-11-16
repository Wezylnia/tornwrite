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

static void test_check_scan_target_is_named_spiffs_check_and_takes_the_flash_layout(void)
{
    const struct scan_target *target = spiffs_check_scan_target();
    const struct fsim_geometry supported_layout = {.sector_size_bytes = 4096U,
                                                   .sector_count = 16U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 1U};
    const struct fsim_geometry other_layout = {.sector_size_bytes = 256U,
                                               .sector_count = 8U,
                                               .read_unit_bytes = 16U,
                                               .program_unit_bytes = 16U};

    TEST_ASSERT_EQUAL_STRING("spiffs_check", target->name);
    TEST_ASSERT_TRUE(target->supports_geometry(&supported_layout));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_layout));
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
    const unsigned long check_not_run =
        stream_count_lines_with_field(output, "violation_rule", "\"oracle_check_not_run\"");
    const unsigned long read_failed =
        stream_count_lines_with_field(output, "violation_rule", "\"store_error_during_check\"");
    const unsigned long not_writable =
        stream_count_lines_with_field(output, "violation_rule", "\"recovery_not_writable\"");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(154U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(0U, partial_value);
    TEST_ASSERT_EQUAL_UINT(0U, check_not_run);
    TEST_ASSERT_EQUAL_UINT(0U, read_failed);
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

/* The flash layouts of the STM32F407 boards that the target takes: four sectors of 16 Kbytes,
 * and seven sectors of 128 Kbytes. Both are read and programmed byte by byte. */
static const struct fsim_geometry spiffs_stm32_16k_layout = {.sector_size_bytes = 16384U,
                                                             .sector_count = 4U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U};
static const struct fsim_geometry spiffs_stm32_128k_layout = {.sector_size_bytes = 131072U,
                                                              .sector_count = 7U,
                                                              .read_unit_bytes = 1U,
                                                              .program_unit_bytes = 1U};

static void test_scan_target_takes_the_stm32f407_layouts(void)
{
    TEST_ASSERT_TRUE(spiffs_scan_target()->supports_geometry(&spiffs_stm32_16k_layout));
    TEST_ASSERT_TRUE(spiffs_scan_target()->supports_geometry(&spiffs_stm32_128k_layout));
}

/* The target refuses a layout that differs from an STM32F407 layout in one parameter: a sector
 * count, a sector size or the program unit. */
static void test_scan_target_refuses_layouts_next_to_the_stm32f407_layouts(void)
{
    const struct scan_target *target = spiffs_scan_target();
    const struct fsim_geometry more_16k_sectors = {.sector_size_bytes = 16384U,
                                                   .sector_count = 5U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 1U};
    const struct fsim_geometry smaller_16k_sectors = {.sector_size_bytes = 8192U,
                                                      .sector_count = 4U,
                                                      .read_unit_bytes = 1U,
                                                      .program_unit_bytes = 1U};
    const struct fsim_geometry more_128k_sectors = {.sector_size_bytes = 131072U,
                                                    .sector_count = 8U,
                                                    .read_unit_bytes = 1U,
                                                    .program_unit_bytes = 1U};
    const struct fsim_geometry word_program_16k = {.sector_size_bytes = 16384U,
                                                   .sector_count = 4U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 4U};
    TEST_ASSERT_FALSE(target->supports_geometry(&more_16k_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&smaller_16k_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&more_128k_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program_16k));
}

/* The campaign of seed 0x20261018 on the 16-Kbyte layout. The update makes 37 flash operations
 * (flash_operations_per_update, from the trace of the update), so it has 74 clean cuts, two per
 * operation; as at 16 sectors of 4096 bytes, it has 6 torn programs, one weak-sector case and
 * one nested recovery case: 82 records. The one violation is the weak-sector case at cut 86,
 * which marks every sector weak at once, a state that one power cut does not produce. */
static void test_campaign_on_the_16k_stm32f407_layout_has_exact_counts(void)
{
    const struct scan_config config = {.flash_geometry = spiffs_stm32_16k_layout,
                                       .workload_seed = UINT64_C(0x20261018)};
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status =
        scan_run_campaign(spiffs_scan_target(), &config, output, &summary);
    const unsigned long not_writable =
        stream_count_lines_with_field(output, "violation_rule", "\"recovery_not_writable\"");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(82U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(74U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(37U, summary.flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(1U, not_writable);
}

/* The campaign of seed 0x20261018 on the 128-Kbyte layout. The update makes 109 flash
 * operations, so it has 218 clean cuts, two per operation, and with the same 6 torn programs,
 * weak-sector case and nested recovery case as the other layouts: 226 records. The one
 * violation is the weak-sector case at cut 240, the cut that the 16 sectors of 4096 bytes also
 * use for it. */
static void test_campaign_on_the_128k_stm32f407_layout_has_exact_counts(void)
{
    const struct scan_config config = {.flash_geometry = spiffs_stm32_128k_layout,
                                       .workload_seed = UINT64_C(0x20261018)};
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status =
        scan_run_campaign(spiffs_scan_target(), &config, output, &summary);
    const unsigned long not_writable =
        stream_count_lines_with_field(output, "violation_rule", "\"recovery_not_writable\"");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(226U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(218U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(109U, summary.flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(1U, not_writable);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_spiffs);
    RUN_TEST(test_check_scan_target_is_named_spiffs_check_and_takes_the_flash_layout);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_campaign_finds_only_a_failed_write_probe);
    RUN_TEST(test_resident_preload_plan_of_spiffs_is_reached_with_77_filler_puts);
    RUN_TEST(test_resident_reclaim_copies_its_residents_before_erasing_its_victim);
    RUN_TEST(test_scan_target_takes_the_stm32f407_layouts);
    RUN_TEST(test_scan_target_refuses_layouts_next_to_the_stm32f407_layouts);
    RUN_TEST(test_campaign_on_the_16k_stm32f407_layout_has_exact_counts);
    RUN_TEST(test_campaign_on_the_128k_stm32f407_layout_has_exact_counts);
    return UNITY_END();
}
