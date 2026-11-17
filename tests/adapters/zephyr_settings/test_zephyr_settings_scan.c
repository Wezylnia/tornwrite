#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_settings_kv/scan_target.h>

#include "scan_internal.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_scan_target_is_named_zephyr_settings(void)
{
    TEST_ASSERT_EQUAL_STRING("zephyr_settings", zephyr_settings_scan_target()->name);
}

/* The target takes the 16 sectors of 4096 bytes with one-byte program units, and refuses the other
 * sector counts and program units. */
static void test_scan_target_supports_only_the_flash_layout(void)
{
    const struct scan_target *target = zephyr_settings_scan_target();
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
                                               .program_unit_bytes = 4U};
    TEST_ASSERT_TRUE(target->supports_geometry(&supported_layout));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_count));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program));
}

/* The store of the target keeps a value that the adapter wrote, under the key that the target was
 * given. */
static void test_store_of_the_target_round_trips_a_value(void)
{
    static const uint8_t key[] = {0x18U, 0x10U, 0x00U, 0x00U};
    static const uint8_t value[] = {0xA5U, 0x5AU};
    const struct fsim_geometry layout = {.sector_size_bytes = 4096U,
                                         .sector_count = 16U,
                                         .read_unit_bytes = 1U,
                                         .program_unit_bytes = 1U};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;
    struct fsim_device *device = NULL;
    void *adapter = NULL;
    const struct scan_target *target = zephyr_settings_scan_target();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&layout, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->format_and_mount(adapter));
    const struct kv_store store = target->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    target->destroy(adapter);
    fsim_device_destroy(device);
}

/* The preloaded campaign of seed 0x20261018 on the flash layout of the target. */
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
    const struct scan_campaign campaign = {.target = zephyr_settings_scan_target(),
                                           .geometry = preload_config.flash_geometry,
                                           .filler_put_count = filler_put_count,
                                           .preload_before_update = true};
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, preload_config.workload_seed, &trace));
    return trace;
}

/* Counts the operations of `kind` in `trace`. */
static size_t count_trace_operations(const struct scan_update_trace *trace,
                                     enum fsim_trace_operation kind)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == kind) {
            ++count;
        }
    }
    return count;
}

/* Counts the operations of `trace` that erase a sector holding a programmed byte: its collections.
 */
static size_t count_collections(const struct scan_update_trace *trace)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].erases_programmed_sector) {
            ++count;
        }
    }
    return count;
}

/* After 2039 filler puts the update of seed 0x20261018 erases one sector, and the erased sector
 * holds programmed bytes. After 2038 filler puts it erases none. The update's append finds the
 * active sector full, so the backend compresses the store, and the rotation that follows erases the
 * oldest sector (settings_fcb_save_priv and settings_fcb_compress in
 * third_party/zephyr/subsys/settings/src/settings_fcb.c). The count is the one that the flash trace
 * of the update shows, not a bound. */
static void test_update_after_zephyr_settings_filler_puts_erases_a_programmed_sector(void)
{
    struct scan_update_trace before = measure_update_after(2038U);
    struct scan_update_trace planned = measure_update_after(2039U);
    const size_t erases_before = count_trace_operations(&before, FSIM_TRACE_OPERATION_ERASE);
    const size_t erases_planned = count_trace_operations(&planned, FSIM_TRACE_OPERATION_ERASE);
    const size_t collections_planned = count_collections(&planned);
    free(before.operations);
    free(planned.operations);
    TEST_ASSERT_EQUAL_UINT(0U, erases_before);
    TEST_ASSERT_EQUAL_UINT(1U, erases_planned);
    TEST_ASSERT_EQUAL_UINT(1U, collections_planned);
}

/* The target names the plain preload plan of seed 0x20261018, and scan_plan_preload returns that
 * plan without measuring every count: 2039 filler puts, the count at which the measured update
 * erases. */
static void test_preload_plan_of_zephyr_settings_is_its_known_count(void)
{
    struct scan_preload_plan plan = {false, 0U};

    TEST_ASSERT_NOT_NULL(zephyr_settings_scan_target()->known_preload);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x20261018),
                             zephyr_settings_scan_target()->known_preload->workload_seed);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(zephyr_settings_scan_target(), &preload_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(2039U, plan.filler_put_count);
}

/* The nested sweep refuses this target, because its static binding has no suspend and no resume.
 * This test pins those preconditions and calls no sweep: a sweep that cut the reads of the load
 * walk would loop the library. The refusal itself is tested in
 * tests/harness/scan/test_nested_sweep.c. */
static void test_nested_sweep_refusal_preconditions_hold_for_zephyr_settings(void)
{
    const struct scan_target *target = zephyr_settings_scan_target();

    TEST_ASSERT_TRUE(target->static_binding);
    TEST_ASSERT_NULL(target->suspend);
    TEST_ASSERT_NULL(target->resume);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_zephyr_settings);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_store_of_the_target_round_trips_a_value);
    RUN_TEST(test_update_after_zephyr_settings_filler_puts_erases_a_programmed_sector);
    RUN_TEST(test_preload_plan_of_zephyr_settings_is_its_known_count);
    RUN_TEST(test_nested_sweep_refusal_preconditions_hold_for_zephyr_settings);
    return UNITY_END();
}
