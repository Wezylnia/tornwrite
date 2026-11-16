/* Statuses that no test returns: NO_MEMORY, from the host allocations of the wrapped library and of
 * the campaign, and COUNTER_OVERFLOW, a 64-bit counter overflow that no campaign reaches. */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "stream_checks.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static bool streams_equal(FILE *left, FILE *right)
{
    unsigned char left_buffer[4096];
    unsigned char right_buffer[4096];
    if (left == NULL || right == NULL || fseek(left, 0L, SEEK_SET) != 0 ||
        fseek(right, 0L, SEEK_SET) != 0) {
        return false;
    }
    for (;;) {
        const size_t left_count = fread(left_buffer, 1U, sizeof(left_buffer), left);
        const size_t right_count = fread(right_buffer, 1U, sizeof(right_buffer), right);
        if (left_count != right_count || memcmp(left_buffer, right_buffer, left_count) != 0) {
            return false;
        }
        if (left_count == 0U) {
            return ferror(left) == 0 && ferror(right) == 0;
        }
    }
}

static struct scan_config littlefs_config(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 256U,
                           .sector_count = 8U,
                           .read_unit_bytes = 16U,
                           .program_unit_bytes = 16U},
        .workload_seed = UINT64_C(0xA11CE),
    };
    return config;
}

/* A library wrapper that counts store puts and mounts. It can fail one put or one mount, it can
 * hide every value from the instance of one mount, it can fail one get of the instance of one
 * mount, and it can hide the remove callback of its store, without touching the flash. The counters
 * are per test and reset by reset_wrapped_faults; number 0 selects nothing. */
struct wrapped_adapter {
    const struct scan_target *inner;
    void *inner_adapter;
    unsigned mount_number;
    unsigned get_count;
};

static unsigned wrapped_put_count;
static unsigned wrapped_fail_put_number;
static unsigned wrapped_mount_count;
static unsigned wrapped_fail_mount_number;
static unsigned wrapped_empty_mount_number;
static unsigned wrapped_skip_put_number;
static unsigned wrapped_fail_get_mount_number;
static unsigned wrapped_fail_get_number;
static bool wrapped_store_has_no_remove;

static void reset_wrapped_faults(unsigned fail_put_number, unsigned fail_mount_number,
                                 unsigned empty_mount_number)
{
    wrapped_put_count = 0U;
    wrapped_fail_put_number = fail_put_number;
    wrapped_mount_count = 0U;
    wrapped_fail_mount_number = fail_mount_number;
    wrapped_empty_mount_number = empty_mount_number;
    wrapped_skip_put_number = 0U;
    wrapped_fail_get_mount_number = 0U;
    wrapped_fail_get_number = 0U;
    wrapped_store_has_no_remove = false;
}

static bool wrapped_supports_geometry(const struct fsim_geometry *geometry)
{
    return littlefs_scan_target()->supports_geometry(geometry);
}

static enum scan_status wrapped_create(struct fsim_device *device, void **adapter_out)
{
    struct wrapped_adapter *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    adapter->inner = littlefs_scan_target();
    const enum scan_status status = adapter->inner->create(device, &adapter->inner_adapter);
    if (status != SCAN_STATUS_OK) {
        free(adapter);
        return status;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void wrapped_destroy(void *adapter_pointer)
{
    struct wrapped_adapter *adapter = adapter_pointer;
    if (adapter == NULL) {
        return;
    }
    adapter->inner->destroy(adapter->inner_adapter);
    free(adapter);
}

static enum scan_status wrapped_format_and_mount(void *adapter_pointer)
{
    struct wrapped_adapter *adapter = adapter_pointer;
    return adapter->inner->format_and_mount(adapter->inner_adapter);
}

static enum scan_status wrapped_mount(void *adapter_pointer)
{
    struct wrapped_adapter *adapter = adapter_pointer;
    ++wrapped_mount_count;
    adapter->mount_number = wrapped_mount_count;
    if (wrapped_mount_count == wrapped_fail_mount_number) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return adapter->inner->mount(adapter->inner_adapter);
}

static enum kv_status wrapped_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                  const uint8_t *value, size_t value_length_bytes)
{
    struct wrapped_adapter *adapter = context;
    ++wrapped_put_count;
    if (wrapped_put_count == wrapped_fail_put_number) {
        return KV_STATUS_IO_ERROR;
    }
    if (wrapped_put_count == wrapped_skip_put_number) {
        return KV_STATUS_OK;
    }
    const struct kv_store store = adapter->inner->as_store(adapter->inner_adapter);
    return store.put(store.context, key, key_length_bytes, value, value_length_bytes);
}

static enum kv_status wrapped_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                  uint8_t *value, size_t value_capacity_bytes,
                                  size_t *value_length_out)
{
    struct wrapped_adapter *adapter = context;
    ++adapter->get_count;
    if (adapter->mount_number != 0U && adapter->mount_number == wrapped_fail_get_mount_number &&
        adapter->get_count == wrapped_fail_get_number) {
        return KV_STATUS_IO_ERROR;
    }
    if (adapter->mount_number != 0U && adapter->mount_number == wrapped_empty_mount_number) {
        return KV_STATUS_NOT_FOUND;
    }
    const struct kv_store store = adapter->inner->as_store(adapter->inner_adapter);
    return store.get(store.context, key, key_length_bytes, value, value_capacity_bytes,
                     value_length_out);
}

static enum kv_status wrapped_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    struct wrapped_adapter *adapter = context;
    const struct kv_store store = adapter->inner->as_store(adapter->inner_adapter);
    return store.remove(store.context, key, key_length_bytes);
}

static enum kv_status wrapped_sync(void *context)
{
    struct wrapped_adapter *adapter = context;
    const struct kv_store store = adapter->inner->as_store(adapter->inner_adapter);
    return store.sync(store.context);
}

static enum kv_status wrapped_reopen(void *context)
{
    struct wrapped_adapter *adapter = context;
    const struct kv_store store = adapter->inner->as_store(adapter->inner_adapter);
    return store.reopen(store.context);
}

static struct kv_store wrapped_as_store(void *adapter_pointer)
{
    const struct kv_store store = {.context = adapter_pointer,
                                   .put = wrapped_put,
                                   .get = wrapped_get,
                                   .remove = wrapped_store_has_no_remove ? NULL : wrapped_remove,
                                   .sync = wrapped_sync,
                                   .reopen = wrapped_reopen};
    return store;
}

static const struct scan_target wrapped_target = {
    .name = "wrapped_littlefs",
    .supports_geometry = wrapped_supports_geometry,
    .create = wrapped_create,
    .destroy = wrapped_destroy,
    .format_and_mount = wrapped_format_and_mount,
    .mount = wrapped_mount,
    .as_store = wrapped_as_store,
};

/* Checks the records of the LittleFS campaign of seed 0xA11CE in `output` against its summary: the
 * counts, one scan_result line per case, and the records of each fault model. Its update makes 188
 * flash operations, 3 of them programs and 1 an erase. Each operation is cut cleanly before and
 * after it, 376 cases; each program and the erase gets a torn case; a weak-sector case and a nested
 * recovery case follow: 376 + 3 + 1 + 1 + 1 = 382 records. The nested case is a clean cut too, so
 * the clean-cut records are the 376 clean cuts and it. */
static void assert_campaign_records_match_summary(FILE *output, const struct scan_summary *summary)
{
    TEST_ASSERT_EQUAL_UINT64(382U, summary->record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary->violation_count);
    TEST_ASSERT_EQUAL_UINT64(376U, summary->clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(3U, summary->torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(382U, stream_count_lines(output));
    TEST_ASSERT_EQUAL_UINT64(382U,
                             stream_count_lines_with_prefix(
                                 output, "{\"schema_version\":1,\"record_type\":\"scan_result\","));
    TEST_ASSERT_EQUAL_UINT64(377U,
                             stream_count_lines_with_field(output, "fault_model", "\"clean_cut\""));
    TEST_ASSERT_EQUAL_UINT64(
        3U, stream_count_lines_with_field(output, "fault_model", "\"torn_program\""));
    TEST_ASSERT_EQUAL_UINT64(
        1U, stream_count_lines_with_field(output, "fault_model", "\"torn_erase\""));
    TEST_ASSERT_EQUAL_UINT64(
        1U, stream_count_lines_with_field(output, "fault_model", "\"weak_sector\""));
    TEST_ASSERT_EQUAL_UINT64(
        1U, stream_count_lines_with_field(
                output, "details",
                "\"nested recovery cut interrupted first mount; retry restored atomic state\""));
}

static void test_campaign_writes_deterministic_jsonl(void)
{
    struct scan_summary first_summary = {0};
    struct scan_summary second_summary = {0};
    FILE *first_output = tmpfile();
    FILE *second_output = tmpfile();
    TEST_ASSERT_NOT_NULL_MESSAGE(first_output, "tmpfile failed");
    TEST_ASSERT_NOT_NULL_MESSAGE(second_output, "tmpfile failed");
    const struct scan_config config = littlefs_config();
    const enum scan_status first_status =
        scan_run_campaign(littlefs_scan_target(), &config, first_output, &first_summary);
    const enum scan_status second_status =
        scan_run_campaign(littlefs_scan_target(), &config, second_output, &second_summary);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, first_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, second_status);
    assert_campaign_records_match_summary(first_output, &first_summary);
    const bool outputs_equal = streams_equal(first_output, second_output);
    // cppcheck-suppress nullPointerOutOfResources
    const int second_close_status = fclose(second_output);
    // cppcheck-suppress nullPointerOutOfResources
    const int first_close_status = fclose(first_output);
    TEST_ASSERT_EQUAL_UINT64(first_summary.record_count, second_summary.record_count);
    TEST_ASSERT_TRUE(outputs_equal);
    TEST_ASSERT_EQUAL_INT(0, second_close_status);
    TEST_ASSERT_EQUAL_INT(0, first_close_status);
}

/* Runs the campaign of `config` on the littlefs target, discards its records and returns its
 * status. */
static enum scan_status run_littlefs_campaign_discarded(const struct scan_config *config,
                                                        struct scan_summary *summary_out)
{
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL_MESSAGE(output, "tmpfile failed");
    const enum scan_status status =
        scan_run_campaign(littlefs_scan_target(), config, output, summary_out);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    return status;
}

/* A cut range of operations 3 to 5 cuts those three operations only. Each cut point runs in both
 * clean-cut phases, before the operation and after it, so the range has six clean-cut cases. The
 * update keeps its operation count, and the range runs neither the weak-sector nor the
 * nested-recovery case, which are not cut points. */
static void test_campaign_cut_range_cuts_only_its_operations(void)
{
    struct scan_summary full_summary = {0};
    struct scan_summary summary = {0};
    const struct scan_config full_config = littlefs_config();
    struct scan_config config = littlefs_config();
    config.first_cut_operation = 3U;
    config.last_cut_operation = 5U;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          run_littlefs_campaign_discarded(&full_config, &full_summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, run_littlefs_campaign_discarded(&config, &summary));
    TEST_ASSERT_EQUAL_UINT64(full_summary.flash_operations_per_update,
                             summary.flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.nested_recovery_cases);
}

/* The range ends at the update's last operation and is refused one operation past it. The last
 * operation alone is a range of two clean-cut cases, one per clean-cut phase. */
static void test_campaign_cut_range_is_refused_one_operation_past_the_update(void)
{
    struct scan_summary full_summary = {0};
    struct scan_summary last_only_summary = {0};
    struct scan_config config = littlefs_config();
    const struct scan_config full_config = littlefs_config();
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          run_littlefs_campaign_discarded(&full_config, &full_summary));
    const uint64_t operation_count = full_summary.flash_operations_per_update;

    config.first_cut_operation = operation_count;
    config.last_cut_operation = operation_count + 1U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          run_littlefs_campaign_discarded(&config, &last_only_summary));

    struct scan_summary accepted_summary = {0};
    config.last_cut_operation = operation_count;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          run_littlefs_campaign_discarded(&config, &accepted_summary));
    TEST_ASSERT_EQUAL_UINT64(2U, accepted_summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(operation_count, accepted_summary.flash_operations_per_update);
}

/* A range whose first bound is zero, or whose last bound is below its first, is refused. */
static void test_campaign_cut_range_refuses_a_zero_first_bound_and_a_reversed_range(void)
{
    struct scan_summary summary = {0};
    struct scan_config config = littlefs_config();

    config.first_cut_operation = 0U;
    config.last_cut_operation = 5U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          run_littlefs_campaign_discarded(&config, &summary));
    config.first_cut_operation = 5U;
    config.last_cut_operation = 4U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          run_littlefs_campaign_discarded(&config, &summary));
}

static void test_campaign_rejects_missing_arguments(void)
{
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    if (output == NULL) {
        TEST_FAIL_MESSAGE("tmpfile failed");
        return;
    }
    const struct scan_config config = littlefs_config();
    const enum scan_status null_stream_status =
        scan_run_campaign(littlefs_scan_target(), &config, NULL, &summary);
    const enum scan_status null_summary_status =
        scan_run_campaign(littlefs_scan_target(), &config, output, NULL);
    const enum scan_status null_target_status = scan_run_campaign(NULL, &config, output, &summary);
    const enum scan_status null_config_status =
        scan_run_campaign(littlefs_scan_target(), NULL, output, &summary);
    const int close_status = fclose(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, null_stream_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, null_summary_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, null_target_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, null_config_status);
    TEST_ASSERT_EQUAL_INT(0, close_status);
}

/* Runs the plain LittleFS campaign of seed 0x20261018 on `geometry`, a layout of the STM32F407
 * boards, and asserts its summary. The update makes 89 flash operations, operations 30 to 118 of
 * the trace, which give 178 clean cuts; its programs at 33, 35 and 117 give 3 torn programs, and it
 * erases no sector, since one block of 16 or 128 Kbytes holds it, so there is no torn erase. With 1
 * weak-sector case and 1 nested recovery case the campaign writes 183 records and finds no
 * violation. */
static void assert_littlefs_stm32f407_campaign(struct fsim_geometry geometry)
{
    struct scan_config config = littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    if (output == NULL) {
        TEST_FAIL_MESSAGE("tmpfile failed");
        return;
    }
    config.flash_geometry = geometry;
    config.workload_seed = UINT64_C(0x20261018);
    const enum scan_status status =
        scan_run_campaign(littlefs_scan_target(), &config, output, &summary);
    const int close_status = fclose(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_INT(0, close_status);
    TEST_ASSERT_EQUAL_UINT64(183U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(178U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(3U, summary.torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.skipped_target_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(89U, summary.flash_operations_per_update);
}

static void test_littlefs_campaign_on_the_16k_stm32f407_layout_finds_no_violation(void)
{
    const struct fsim_geometry layout_16k = {.sector_size_bytes = 16384U,
                                             .sector_count = 4U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    assert_littlefs_stm32f407_campaign(layout_16k);
}

static void test_littlefs_campaign_on_the_128k_stm32f407_layout_finds_no_violation(void)
{
    const struct fsim_geometry layout_128k = {.sector_size_bytes = 131072U,
                                              .sector_count = 7U,
                                              .read_unit_bytes = 1U,
                                              .program_unit_bytes = 1U};
    assert_littlefs_stm32f407_campaign(layout_128k);
}

static void test_campaign_rejects_geometry_the_library_cannot_use(void)
{
    struct scan_config config = littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    if (output == NULL) {
        TEST_FAIL_MESSAGE("tmpfile failed");
        return;
    }
    config.flash_geometry.program_unit_bytes = 3U;
    const enum scan_status status =
        scan_run_campaign(littlefs_scan_target(), &config, output, &summary);
    const int close_status = fclose(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, status);
    TEST_ASSERT_EQUAL_INT(0, close_status);
}

static void test_campaign_rejects_geometry_whose_choice_count_overflows(void)
{
    struct scan_config config = littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    if (output == NULL) {
        TEST_FAIL_MESSAGE("tmpfile failed");
        return;
    }
    config.flash_geometry.sector_size_bytes = SIZE_MAX / 4U;
    config.flash_geometry.sector_count = 16U;
    config.flash_geometry.read_unit_bytes = 1U;
    config.flash_geometry.program_unit_bytes = 1U;
    const enum scan_status status = scan_run_campaign(&wrapped_target, &config, output, &summary);
    const int close_status = fclose(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, status);
    TEST_ASSERT_EQUAL_INT(0, close_status);
}

static void test_campaign_reports_update_rejected_without_power_cut(void)
{
    const struct scan_config config = littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    if (output == NULL) {
        TEST_FAIL_MESSAGE("tmpfile failed");
        return;
    }
    /* Puts 1 and 2 belong to the measurement case. Put 3 creates the first cut case and put 4 is
     * its update, which the wrapper rejects before any flash operation runs. */
    reset_wrapped_faults(4U, 0U, 0U);
    const enum scan_status status = scan_run_campaign(&wrapped_target, &config, output, &summary);
    const int close_status = fclose(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR, status);
    TEST_ASSERT_EQUAL_INT(0, close_status);
}

/* The start of the violating record of the first cut case of the wrapped LittleFS campaign, up to
 * its violation fields. */
#define WRAPPED_FIRST_CUT_RECORD                                                                   \
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"wrapped_littlefs\","      \
    "\"workload_seed\":659918,\"cut_operation_index\":30,\"fault_model\":\"clean_cut\","           \
    "\"choice_sequence\":[0],"

/* The violating record of the campaign, whose details must not name the library. */
#define DETAILS_VIOLATION_RECORD                                                                   \
    WRAPPED_FIRST_CUT_RECORD                                                                       \
    "\"violation_rule\":\"recovery_mount_failed\",\"details\":\"library did not mount after "      \
    "interruption\"}\n"

static void test_campaign_details_do_not_name_the_library(void)
{
    const struct scan_config config = littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    if (output == NULL) {
        TEST_FAIL_MESSAGE("tmpfile failed");
        return;
    }
    /* The first mount of the campaign is the recovery mount of its first cut case. */
    reset_wrapped_faults(0U, 1U, 0U);
    const enum scan_status status = scan_run_campaign(&wrapped_target, &config, output, &summary);
    const unsigned long violation_lines =
        stream_count_lines_equal(output, DETAILS_VIOLATION_RECORD);
    const int close_status = fclose(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(1U, violation_lines);
    TEST_ASSERT_EQUAL_INT(0, close_status);
}

/* Runs the wrapped LittleFS campaign with the given faults and checks that it records exactly one
 * violation, and that the output holds `expected_line`, the violating record with its newline. */
static void assert_armed_campaign_records_single_violation(const char *expected_line)
{
    const struct scan_config config = littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status = scan_run_campaign(&wrapped_target, &config, output, &summary);
    const unsigned long expected_lines = stream_count_lines_equal(output, expected_line);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(1U, expected_lines);
}

static void assert_single_violation_with(unsigned fail_put_number, unsigned fail_mount_number,
                                         unsigned empty_mount_number, const char *expected_line)
{
    reset_wrapped_faults(fail_put_number, fail_mount_number, empty_mount_number);
    assert_armed_campaign_records_single_violation(expected_line);
}

/* Runs the wrapped campaign with get number `get_number` of the instance of mount `mount_number`
 * failing with IO_ERROR, and checks as assert_single_violation_with does. */
static void assert_single_violation_with_failed_get(unsigned mount_number, unsigned get_number,
                                                    const char *expected_line)
{
    reset_wrapped_faults(0U, 0U, 0U);
    wrapped_fail_get_mount_number = mount_number;
    wrapped_fail_get_number = get_number;
    assert_armed_campaign_records_single_violation(expected_line);
}

/* Mount 1 is the recovery mount of the first cut case and mount 2 its second cold mount. A second
 * mount that fails after the first succeeded is a divergence of two opens of one image. */
static void test_campaign_reports_a_failed_second_mount_as_mount_divergence(void)
{
    assert_single_violation_with(
        0U, 2U, 0U,
        WRAPPED_FIRST_CUT_RECORD
        "\"violation_rule\":\"mount_divergence\",\"details\":\"second cold "
        "mount failed after the first one succeeded\"}\n");
}

/* The instance of mount 2 finds no value where the recovery mount of the same case found one. */
static void test_campaign_reports_a_second_mount_that_loses_the_value(void)
{
    assert_single_violation_with(
        0U, 0U, 2U,
        WRAPPED_FIRST_CUT_RECORD
        "\"violation_rule\":\"mount_divergence\",\"details\":\"second cold "
        "mount differs from the first\"}\n");
}

/* Puts 1 and 2 belong to the measurement case and puts 3 and 4 to the first cut case. Put 5 is that
 * case's write probe after recovery. */
static void test_campaign_reports_a_rejected_write_probe(void)
{
    assert_single_violation_with(5U, 0U, 0U,
                                 WRAPPED_FIRST_CUT_RECORD
                                 "\"violation_rule\":\"recovery_not_writable\",\"details\":\"store "
                                 "could not write, read back and remove the probe key\"}\n");
}

/* A get that fails with IO_ERROR is a result of the recovered store, so every check that reads
 * the store names it as the rule store_error_during_check, not as a failure of the oracle. The
 * tracked keys of the campaign are the workload key alone, so each check reads it once per
 * instance. Mount 1 is the recovery mount of the first cut case: its get 1 is the state check, and
 * its get 2 is the copy of the first mount's values. Mount 2 is the second cold mount: its get 1 is
 * the comparison with the copy, and its get 2 is the probe's check that the probe key is absent. */
static void
test_campaign_records_a_failed_get_of_the_state_check_as_a_store_error_during_check(void)
{
    assert_single_violation_with_failed_get(
        1U, 1U,
        WRAPPED_FIRST_CUT_RECORD "\"violation_rule\":\"store_error_during_check\","
                                 "\"details\":\"oracle could not compare recovered state\"}\n");
}

static void
test_campaign_records_a_failed_get_of_the_first_mount_copy_as_a_store_error_during_check(void)
{
    assert_single_violation_with_failed_get(
        1U, 2U,
        WRAPPED_FIRST_CUT_RECORD
        "\"violation_rule\":\"store_error_during_check\","
        "\"details\":\"oracle could not copy the value of the first mount\"}\n");
}

static void
test_campaign_records_a_failed_get_of_the_second_mount_as_a_store_error_during_check(void)
{
    assert_single_violation_with_failed_get(
        2U, 1U,
        WRAPPED_FIRST_CUT_RECORD "\"violation_rule\":\"store_error_during_check\","
                                 "\"details\":\"oracle could not compare the two mounts\"}\n");
}

static void
test_campaign_records_a_failed_get_of_the_write_probe_as_a_store_error_during_check(void)
{
    assert_single_violation_with_failed_get(
        2U, 2U,
        WRAPPED_FIRST_CUT_RECORD "\"violation_rule\":\"store_error_during_check\","
                                 "\"details\":\"oracle could not run the write probe\"}\n");
}

/* A store without a remove function cannot run the write probe: the oracle refuses the call with
 * INVALID_ARGUMENT, a check that did not run, so the record names oracle_check_not_run and not the
 * store. */
static void test_campaign_records_a_write_probe_that_cannot_run_as_oracle_check_not_run(void)
{
    const struct scan_config config = littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    reset_wrapped_faults(0U, 0U, 0U);
    wrapped_store_has_no_remove = true;
    const enum scan_status status = scan_run_campaign(&wrapped_target, &config, output, &summary);
    const unsigned long not_run_lines =
        stream_count_lines_with_field(output, "violation_rule", "\"oracle_check_not_run\"");
    const unsigned long probe_details_lines = stream_count_lines_with_field(
        output, "details", "\"oracle could not run the write probe\"");
    const unsigned long store_error_lines =
        stream_count_lines_with_field(output, "violation_rule", "\"store_error_during_check\"");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    /* The campaign writes 382 records, as test_campaign_writes_deterministic_jsonl counts, and each
     * record's check ends with the write probe, which the store without remove refuses. */
    TEST_ASSERT_EQUAL_UINT64(382U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(382U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(382U, not_run_lines);
    TEST_ASSERT_EQUAL_UINT64(382U, probe_details_lines);
    TEST_ASSERT_EQUAL_UINT64(0U, store_error_lines);
}

/* The start of every record of a retry campaign, up to the library name. */
#define RETRY_RECORD_PREFIX "{\"schema_version\":1,\"record_type\":\"scan_retry_result\","

/* The start of the record of the first cut case of the LittleFS retry campaign, up to its choice
 * sequence. The cut is at operation 30, the first operation of the update. */
#define RETRY_FIRST_CUT_RECORD                                                                     \
    RETRY_RECORD_PREFIX "\"library\":\"wrapped_littlefs\",\"workload_seed\":659918,"               \
                        "\"cut_operation_index\":30,\"fault_model\":\"clean_cut\","                \
                        "\"choice_sequence\":[0],"

/* Checks the counts of the LittleFS campaign with the retry on and no fault armed: 380 cases, of
 * which 376 are clean cuts, 3 torn programs and 1 torn erase, with no skipped target, weak-sector
 * case or nested case. */
static void assert_retry_campaign_counts(const struct scan_summary *summary)
{
    TEST_ASSERT_EQUAL_UINT64(380U, summary->record_count);
    TEST_ASSERT_EQUAL_UINT64(376U, summary->clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(3U, summary->torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary->weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary->nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary->skipped_target_count);
}

/* The configuration of the LittleFS campaign with the retry of an interrupted update switched on.
 */
static struct scan_config retry_littlefs_config(void)
{
    struct scan_config config = littlefs_config();
    config.retry_interrupted_update = true;
    return config;
}

/* Runs the wrapped LittleFS campaign with the retry on and the given faults. It checks that exactly
 * one violation is recorded, that the counts are those of assert_retry_campaign_counts, and that
 * the output holds `expected_line`, the violating record with its newline. Puts 1 and 2 belong to
 * the measurement, and puts 3 and 4 to the first cut case, a clean cut before the first operation
 * of the update. So put 5 is the retry of that case's update. */
static void assert_retry_violation(unsigned fail_put_number, unsigned empty_mount_number,
                                   unsigned skip_put_number, const char *expected_line)
{
    const struct scan_config config = retry_littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    reset_wrapped_faults(fail_put_number, 0U, empty_mount_number);
    wrapped_skip_put_number = skip_put_number;
    const enum scan_status status = scan_run_campaign(&wrapped_target, &config, output, &summary);
    const unsigned long expected_lines = stream_count_lines_equal(output, expected_line);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    assert_retry_campaign_counts(&summary);
    TEST_ASSERT_EQUAL_UINT64(1U, expected_lines);
}

/* The first check of a retried case is the cut-atomicity check of the recovered state. The
 * recovered instance hides the key's value, so that state is neither the state before nor after the
 * update, and the case records that failure without retrying the put. */
static void test_retry_reports_a_recovered_state_that_is_neither_state(void)
{
    assert_retry_violation(0U, 1U, 0U,
                           RETRY_FIRST_CUT_RECORD
                           "\"violation_rule\":\"cut_partial_value\","
                           "\"details\":\"recovered state is neither complete update state\"}\n");
}

/* The retried put of the new value fails on the recovered instance, and the case records that. */
static void test_retry_reports_a_put_that_the_recovered_library_rejects(void)
{
    assert_retry_violation(5U, 0U, 0U,
                           RETRY_FIRST_CUT_RECORD
                           "\"violation_rule\":\"recovery_not_writable\","
                           "\"details\":\"the interrupted update could not be put again after "
                           "recovery\"}\n");
}

/* The retried put reports OK, but the store does not hold the new value after it. */
static void test_retry_reports_a_committed_state_without_the_new_value(void)
{
    assert_retry_violation(0U, 0U, 5U,
                           RETRY_FIRST_CUT_RECORD
                           "\"violation_rule\":\"confirmed_write_missing\","
                           "\"details\":\"retried update does not hold the new value\"}\n");
}

/* A retry campaign writes one scan_retry_result record for each of its cases and no other record.
 * With no fault armed it records no violation, and its counts are those of
 * assert_retry_campaign_counts. */
static void test_retry_campaign_writes_retry_records_and_no_stress_cases(void)
{
    const struct scan_config config = retry_littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    reset_wrapped_faults(0U, 0U, 0U);
    const enum scan_status status = scan_run_campaign(&wrapped_target, &config, output, &summary);
    const unsigned long retry_line_count =
        stream_count_lines_with_prefix(output, RETRY_RECORD_PREFIX);
    const unsigned long line_count = stream_count_lines(output);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    assert_retry_campaign_counts(&summary);
    TEST_ASSERT_EQUAL_UINT64(380U, line_count);
    TEST_ASSERT_EQUAL_UINT64(380U, retry_line_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_retry_reports_a_recovered_state_that_is_neither_state);
    RUN_TEST(test_retry_reports_a_put_that_the_recovered_library_rejects);
    RUN_TEST(test_retry_reports_a_committed_state_without_the_new_value);
    RUN_TEST(test_retry_campaign_writes_retry_records_and_no_stress_cases);
    RUN_TEST(test_campaign_writes_deterministic_jsonl);
    RUN_TEST(test_campaign_cut_range_cuts_only_its_operations);
    RUN_TEST(test_campaign_cut_range_is_refused_one_operation_past_the_update);
    RUN_TEST(test_campaign_cut_range_refuses_a_zero_first_bound_and_a_reversed_range);
    RUN_TEST(test_campaign_rejects_missing_arguments);
    RUN_TEST(test_campaign_rejects_geometry_the_library_cannot_use);
    RUN_TEST(test_littlefs_campaign_on_the_16k_stm32f407_layout_finds_no_violation);
    RUN_TEST(test_littlefs_campaign_on_the_128k_stm32f407_layout_finds_no_violation);
    RUN_TEST(test_campaign_rejects_geometry_whose_choice_count_overflows);
    RUN_TEST(test_campaign_reports_update_rejected_without_power_cut);
    RUN_TEST(test_campaign_details_do_not_name_the_library);
    RUN_TEST(test_campaign_reports_a_failed_second_mount_as_mount_divergence);
    RUN_TEST(test_campaign_reports_a_second_mount_that_loses_the_value);
    RUN_TEST(test_campaign_reports_a_rejected_write_probe);
    RUN_TEST(test_campaign_records_a_failed_get_of_the_state_check_as_a_store_error_during_check);
    RUN_TEST(
        test_campaign_records_a_failed_get_of_the_first_mount_copy_as_a_store_error_during_check);
    RUN_TEST(test_campaign_records_a_failed_get_of_the_second_mount_as_a_store_error_during_check);
    RUN_TEST(test_campaign_records_a_failed_get_of_the_write_probe_as_a_store_error_during_check);
    RUN_TEST(test_campaign_records_a_write_probe_that_cannot_run_as_oracle_check_not_run);
    return UNITY_END();
}
