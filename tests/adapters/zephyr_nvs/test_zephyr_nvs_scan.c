#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <scan/deferred_case.h>
#include <scan/sample.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>

#include "scan_internal.h"
#include "stream_checks.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_scan_target_is_named_zephyr_nvs(void)
{
    TEST_ASSERT_EQUAL_STRING("zephyr_nvs", zephyr_nvs_scan_target()->name);
}

static void test_scan_target_supports_only_the_flash_layout(void)
{
    const struct scan_target *target = zephyr_nvs_scan_target();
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

/* The target takes the 16 sectors of 4096 bytes with 4-byte program units, and the 8 sectors of 256
 * bytes with 16-byte program units: NVS writes in blocks of at most NVS_BLOCK_SIZE, 32 bytes, and
 * both program units are within that limit (subsys/kvss/nvs/nvs.c, nvs_mount). */
static void test_scan_target_supports_the_word_program_and_the_small_sector_geometries(void)
{
    const struct scan_target *target = zephyr_nvs_scan_target();
    const struct fsim_geometry word_program_layout = {.sector_size_bytes = 4096U,
                                                      .sector_count = 16U,
                                                      .read_unit_bytes = 1U,
                                                      .program_unit_bytes = 4U};
    const struct fsim_geometry small_sector_layout = {.sector_size_bytes = 256U,
                                                      .sector_count = 8U,
                                                      .read_unit_bytes = 1U,
                                                      .program_unit_bytes = 16U};
    TEST_ASSERT_TRUE(target->supports_geometry(&word_program_layout));
    TEST_ASSERT_TRUE(target->supports_geometry(&small_sector_layout));
}

/* The target takes the 4 sectors of 16,384 bytes of the STM32F407 board, and not the 7 sectors of
 * 131,072 bytes of the other board: NVS refuses a sector above 64 Kbytes, since it keeps the offset
 * inside a sector in 16 bits. A word program unit and another sector count on 16,384-byte sectors
 * are refused, as on the 4096-byte layout. */
static void test_scan_target_supports_the_16k_stm32f407_layout_and_not_the_128k_one(void)
{
    const struct scan_target *target = zephyr_nvs_scan_target();
    const struct fsim_geometry layout_16k = {.sector_size_bytes = 16384U,
                                             .sector_count = 4U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    const struct fsim_geometry layout_128k = {.sector_size_bytes = 131072U,
                                              .sector_count = 7U,
                                              .read_unit_bytes = 1U,
                                              .program_unit_bytes = 1U};
    const struct fsim_geometry other_sector_count = {.sector_size_bytes = 16384U,
                                                     .sector_count = 5U,
                                                     .read_unit_bytes = 1U,
                                                     .program_unit_bytes = 1U};
    const struct fsim_geometry word_program = {.sector_size_bytes = 16384U,
                                               .sector_count = 4U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = 4U};
    TEST_ASSERT_TRUE(target->supports_geometry(&layout_16k));
    TEST_ASSERT_FALSE(target->supports_geometry(&layout_128k));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_count));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program));
}

/* Creates and formats the target's store on a fresh simulated device with the flash layout. */
static void create_formatted_target(struct fsim_device **device_out, void **adapter_out)
{
    const struct fsim_geometry layout = {.sector_size_bytes = 4096U,
                                         .sector_count = 16U,
                                         .read_unit_bytes = 1U,
                                         .program_unit_bytes = 1U};
    const struct scan_target *target = zephyr_nvs_scan_target();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&layout, &fsim_profile_generic_nor, device_out));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(*device_out, adapter_out));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->format_and_mount(*adapter_out));
}

/* NVS addresses an entry by the low sixteen bits of its key, so keys that differ only in their two
 * high bytes name the same entry. */
static void test_store_addresses_an_entry_by_the_low_sixteen_bits_of_its_key(void)
{
    static const uint8_t first_key[] = {0x18U, 0x10U, 0x00U, 0x00U};
    static const uint8_t second_key[] = {0x18U, 0x10U, 0x34U, 0x12U};
    static const uint8_t value[] = {0xA5U, 0x5AU};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;
    struct fsim_device *device = NULL;
    void *adapter = NULL;

    create_formatted_target(&device, &adapter);
    const struct kv_store store = zephyr_nvs_scan_target()->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, first_key, sizeof(first_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, second_key, sizeof(second_key),
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    zephyr_nvs_scan_target()->destroy(adapter);
    fsim_device_destroy(device);
}

/* NVS reserves the id 0xFFFF, so a key whose low sixteen bits are 0xFFFF is refused. */
static void test_store_refuses_a_key_whose_low_sixteen_bits_are_the_reserved_id(void)
{
    static const uint8_t reserved_key[] = {0xFFU, 0xFFU, 0x00U, 0x00U};
    static const uint8_t value[] = {0x01U};
    struct fsim_device *device = NULL;
    void *adapter = NULL;

    create_formatted_target(&device, &adapter);
    const struct kv_store store = zephyr_nvs_scan_target()->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, reserved_key, sizeof(reserved_key), value, sizeof(value)));
    zephyr_nvs_scan_target()->destroy(adapter);
    fsim_device_destroy(device);
}

/* The weak-sector stress record of the plain campaign, which the campaign writes at cut 1606. */
static const char weak_sector_stress_record[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"zephy"
    "r_nvs\",\"workload_seed\":539365400,\"cut_operation_index\":1606,\"fau"
    "lt_model\":\"weak_sector\",\"choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1"
    ",0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,2,2,2,0,1,0,1,2,2,1"
    ",1,0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2"
    ",1,2,1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0,0,1,1,1"
    ",0,2,2,0,0,0,2,1,1,2,1,2,2,2,0,2,1,0,1,2,0,1,2,1,1,1,0,0,0,0,0,0"
    ",1,0,1,0,0,0],\"violation_rule\":\"confirmed_write_missing\",\"detail"
    "s\":\"committed update differs from the expected state\"}\n";

/* Pins the campaign result for seed 0x20261018. The update makes 5 flash operations, which give 10
 * clean cuts; with 2 torn programs, 1 weak-sector case and 1 nested recovery case, the campaign
 * writes 14 records. Its one violation is the weak-sector case at cut 1606. The case marks every
 * sector weak, so it is a stress case, and its violation is recorded and never a library bug: the
 * committed state differs from the expected one after an accepted update. */
static void test_campaign_finds_only_the_weak_sector_stress_case(void)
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
        scan_run_campaign(zephyr_nvs_scan_target(), &config, output, &summary);
    const unsigned long weak_sector_records =
        stream_count_lines_with_field(output, "fault_model", "\"weak_sector\"");
    const unsigned long weak_sector_stress_lines =
        stream_count_lines_equal(output, weak_sector_stress_record);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(14U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(1U, weak_sector_records);
    TEST_ASSERT_EQUAL_UINT(1U, weak_sector_stress_lines);
}

/* The weak-sector stress record of the plain campaign on the 4 sectors of 16,384 bytes of the
 * STM32F407 board, which the campaign writes at cut 6166. Its choice sequence is the one of the
 * 4096-byte layout. */
static const char weak_sector_stress_record_16k[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":"
    "\"zephyr_nvs\",\"workload_seed\":539365400,\"cut_operation_index\""
    ":6166,\"fault_model\":\"weak_sector\",\"choice_sequence\":[1,2,1,1"
    ",1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,2,2,2,0"
    ",1,0,1,2,2,1,1,0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1"
    ",0,1,1,1,2,1,2,1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0"
    ",0,1,1,1,0,2,2,0,0,0,2,1,1,2,1,2,2,2,0,2,1,0,1,2,0,1,2,1,1,1,0,0,0"
    ",0,0,0,1,0,1,0,0,0],\"violation_rule\":\"confirmed_write_missing\""
    ",\"details\":\"committed update differs from the expected state\"}"
    "\n";

/* Pins the campaign result for seed 0x20261018 on the 4 sectors of 16,384 bytes of the STM32F407
 * board. The update makes 5 flash operations, operations 3087 to 3091 of the trace, which give 10
 * clean cuts; the programs at 3090 and 3091 give 2 torn programs, and with 1 weak-sector case and 1
 * nested recovery case the campaign writes 14 records, as on the 4096-byte layout. The nested case
 * cuts the update at 3087 and then its first recovery mount, and is written with the clean-cut
 * model, so 11 records have that model. Its one violation is the weak-sector stress case, at cut
 * 6166. */
static void test_campaign_on_the_16k_stm32f407_layout_finds_only_the_weak_sector_stress_case(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 16384U,
                           .sector_count = 4U,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = UINT64_C(0x20261018),
    };
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status =
        scan_run_campaign(zephyr_nvs_scan_target(), &config, output, &summary);
    const unsigned long clean_cut_records =
        stream_count_lines_with_field(output, "fault_model", "\"clean_cut\"");
    const unsigned long torn_program_records =
        stream_count_lines_with_field(output, "fault_model", "\"torn_program\"");
    const unsigned long weak_sector_stress_lines =
        stream_count_lines_equal(output, weak_sector_stress_record_16k);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(14U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(11U, clean_cut_records);
    TEST_ASSERT_EQUAL_UINT(2U, torn_program_records);
    TEST_ASSERT_EQUAL_UINT(1U, weak_sector_stress_lines);
}

/* The preloaded campaign of seed 0x20261018 on the flash layout. */
static const struct scan_config preload_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
};

/* Measures the update of the preloaded campaign after `filler_put_count` filler puts. The caller
 * frees the operations of the trace. */
static struct scan_update_trace measure_update_after(uint32_t filler_put_count)
{
    const struct scan_campaign campaign = {.target = zephyr_nvs_scan_target(),
                                           .geometry = preload_config.flash_geometry,
                                           .filler_put_count = filler_put_count,
                                           .preload_before_update = true};
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, preload_config.workload_seed, &trace));
    return trace;
}

/* Counts the operations of `kind` in `trace` that start at `offset_in_sector` of a 4096-byte
 * sector; an offset of 4096 counts every operation of that kind. */
static size_t count_trace_operations(const struct scan_update_trace *trace,
                                     enum fsim_trace_operation kind, uint64_t offset_in_sector)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        const struct scan_update_operation *operation = &trace->operations[index];
        if (operation->kind == kind &&
            (offset_in_sector == 4096U || operation->address_bytes % 4096U == offset_in_sector)) {
            ++count;
        }
    }
    return count;
}

/* The plan's count is the smallest one whose update erases a sector: the update after one filler
 * put fewer erases none. */
static void test_preload_plan_of_zephyr_nvs_is_the_smallest_count_that_erases(void)
{
    struct scan_preload_plan plan = {false, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(zephyr_nvs_scan_target(), &preload_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    /* The update of this layout erases a sector after 168 filler puts, and the update after 167
     * does not, as the assertions below show. */
    TEST_ASSERT_EQUAL_UINT32(168U, plan.filler_put_count);
    struct scan_update_trace before = measure_update_after(plan.filler_put_count - 1U);
    struct scan_update_trace planned = measure_update_after(plan.filler_put_count);
    const size_t erases_before = count_trace_operations(&before, FSIM_TRACE_OPERATION_ERASE, 4096U);
    const size_t erases_planned =
        count_trace_operations(&planned, FSIM_TRACE_OPERATION_ERASE, 4096U);
    free(before.operations);
    free(planned.operations);
    TEST_ASSERT_EQUAL_UINT(0U, erases_before);
    /* The update after 168 filler puts erases one sector. */
    TEST_ASSERT_EQUAL_UINT(1U, erases_planned);
}

/* The preloaded update closes a sector: NVS writes the close ATE, 8 bytes, into the last 8 bytes of
 * the sector (nvs_sector_close in third_party/zephyr/subsys/kvss/nvs/nvs.c). That program is one
 * of the update's programs, so the campaign cuts it with a torn-program case. */
static void test_preloaded_nvs_update_programs_the_close_ate_of_a_sector(void)
{
    struct scan_preload_plan plan = {false, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(zephyr_nvs_scan_target(), &preload_config, &plan));
    struct scan_update_trace planned = measure_update_after(plan.filler_put_count);
    const size_t close_ate_programs =
        count_trace_operations(&planned, FSIM_TRACE_OPERATION_PROGRAM, 4088U);
    free(planned.operations);
    TEST_ASSERT_EQUAL_UINT(1U, close_ate_programs);
}

/* With the filler key in both models and in the copy of the first mount, the preloaded campaign
 * finds what the plain campaign finds: the weak-sector stress case alone. */
static void test_preloaded_campaign_finds_only_the_weak_sector_stress_case(void)
{
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status =
        scan_run_campaign(zephyr_nvs_scan_target(), &preload_config, output, &summary);
    const unsigned long divergences =
        stream_count_lines_with_field(output, "violation_rule", "\"mount_divergence\"");
    const unsigned long committed_state_violations =
        stream_count_lines_with_field(output, "violation_rule", "\"confirmed_write_missing\"");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_FALSE(summary.preload_not_reached);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT(0U, divergences);
    TEST_ASSERT_EQUAL_UINT(1U, committed_state_violations);
}

/* The configuration of the per-byte sampling checks: 16 sectors of 4096 bytes in the one layout
 * that the target accepts, with the workload seed of the pilot. */
static const struct scan_config nvs_sample_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

/* The program operation at cut 810 has torn-program offset 4. scan_torn_program_offset gives the
 * offset as the cut index minus the operation count before the update (harness/scan/src/replay.c).
 */
#define NVS_SAMPLED_CUT    810U
#define NVS_SAMPLED_OFFSET 4U

/* The rule and details of the first violating per-byte sample at cut 810: the write probe after the
 * recovery is rejected. */
#define NVS_VIOLATION_RULE    "recovery_not_writable"
#define NVS_VIOLATION_DETAILS "store could not write, read back and remove the probe key"

/* Sample 0 of the per-byte model, with one value change at cut 810, reports no violation. The
 * deferred case that draws from the same seed, the workload seed plus the offset, reports none too.
 */
static void test_first_per_byte_sample_has_the_deferred_outcome(void)
{
    const struct scan_campaign campaign = {.target = zephyr_nvs_scan_target(),
                                           .geometry = nvs_sample_config.flash_geometry};
    uint64_t offset = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_torn_program_offset(&campaign, nvs_sample_config.workload_seed,
                                                   NVS_SAMPLED_CUT, &offset));
    TEST_ASSERT_EQUAL_UINT64(NVS_SAMPLED_OFFSET, offset);

    struct scan_sample_result sample = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_sample_cut(zephyr_nvs_scan_target(), &nvs_sample_config,
                                          NVS_SAMPLED_CUT, SCAN_SAMPLE_PER_BYTE, 1U, 1U, &sample));
    TEST_ASSERT_EQUAL_UINT64(0U, sample.violating_sample_count);
    TEST_ASSERT_NULL(sample.violation_rule);
    TEST_ASSERT_EQUAL_STRING("no sample violated an oracle rule", sample.details);
    scan_sample_result_destroy(&sample);

    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_random(nvs_sample_config.workload_seed + offset, &driver));
    struct scan_deferred_result deferred = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(zephyr_nvs_scan_target(), &nvs_sample_config,
                                                 NVS_SAMPLED_CUT, 1U, driver, NULL, &deferred));
    choice_driver_destroy(driver);
    TEST_ASSERT_NULL(deferred.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", deferred.details);
}

/* A sample count of 6 holds the samples 0 to 5, and the first violation is the sixth, sample 5. The
 * deferred case of that violation runs from the seed of sample 5: the workload seed plus the offset
 * plus 5 shifted by 32 bits. */
static void test_first_violating_per_byte_sample_has_the_deferred_outcome_of_its_seed(void)
{
    struct scan_sample_result sample = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_sample_cut(zephyr_nvs_scan_target(), &nvs_sample_config,
                                          NVS_SAMPLED_CUT, SCAN_SAMPLE_PER_BYTE, 1U, 6U, &sample));
    TEST_ASSERT_EQUAL_UINT64(1U, sample.violating_sample_count);
    TEST_ASSERT_EQUAL_UINT64(6U, sample.first_violation_sample);
    TEST_ASSERT_EQUAL_STRING(NVS_VIOLATION_RULE, sample.violation_rule);
    TEST_ASSERT_EQUAL_STRING(NVS_VIOLATION_DETAILS, sample.details);
    scan_sample_result_destroy(&sample);

    const uint64_t sample_seed =
        nvs_sample_config.workload_seed + NVS_SAMPLED_OFFSET + (UINT64_C(5) << 32U);
    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(sample_seed, &driver));
    struct scan_deferred_result deferred = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(zephyr_nvs_scan_target(), &nvs_sample_config,
                                                 NVS_SAMPLED_CUT, 1U, driver, NULL, &deferred));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_STRING(NVS_VIOLATION_RULE, deferred.violation_rule);
    TEST_ASSERT_EQUAL_STRING(NVS_VIOLATION_DETAILS, deferred.details);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_first_per_byte_sample_has_the_deferred_outcome);
    RUN_TEST(test_first_violating_per_byte_sample_has_the_deferred_outcome_of_its_seed);
    RUN_TEST(test_preload_plan_of_zephyr_nvs_is_the_smallest_count_that_erases);
    RUN_TEST(test_preloaded_nvs_update_programs_the_close_ate_of_a_sector);
    RUN_TEST(test_preloaded_campaign_finds_only_the_weak_sector_stress_case);
    RUN_TEST(test_scan_target_is_named_zephyr_nvs);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_scan_target_supports_the_word_program_and_the_small_sector_geometries);
    RUN_TEST(test_scan_target_supports_the_16k_stm32f407_layout_and_not_the_128k_one);
    RUN_TEST(test_store_addresses_an_entry_by_the_low_sixteen_bits_of_its_key);
    RUN_TEST(test_store_refuses_a_key_whose_low_sixteen_bits_are_the_reserved_id);
    RUN_TEST(test_campaign_finds_only_the_weak_sector_stress_case);
    RUN_TEST(test_campaign_on_the_16k_stm32f407_layout_finds_only_the_weak_sector_stress_case);
    return UNITY_END();
}
