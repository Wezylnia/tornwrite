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

void setUp(void)
{
}

void tearDown(void)
{
}

static bool stream_contains(FILE *stream, const char *needle)
{
    char buffer[4352];
    const size_t needle_length = strlen(needle);
    size_t carry_length = 0U;
    if (stream == NULL || fseek(stream, 0L, SEEK_SET) != 0 ||
        needle_length >= sizeof(buffer) - 4096U) {
        return false;
    }
    for (;;) {
        const size_t read_length = fread(&buffer[carry_length], 1U, 4096U, stream);
        buffer[carry_length + read_length] = '\0';
        if (strstr(buffer, needle) != NULL) {
            return true;
        }
        if (read_length == 0U) {
            return false;
        }
        const size_t total_length = carry_length + read_length;
        size_t next_carry_length = needle_length > 1U ? needle_length - 1U : 0U;
        if (next_carry_length > total_length) {
            next_carry_length = total_length;
        }
        memmove(buffer, &buffer[total_length - next_carry_length], next_carry_length);
        carry_length = next_carry_length;
    }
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

static bool stream_line_count(FILE *stream, unsigned long *count_out)
{
    int character = 0;
    int last_character = '\n';
    unsigned long count = 0UL;
    if (stream == NULL || fseek(stream, 0L, SEEK_SET) != 0) {
        return false;
    }
    while ((character = fgetc(stream)) != EOF) {
        if (character == '\n') {
            ++count;
        }
        last_character = character;
    }
    if (ferror(stream) != 0 || last_character != '\n') {
        return false;
    }
    *count_out = count;
    return true;
}

static bool campaign_counts_are_valid(const struct scan_summary *summary, FILE *output)
{
    unsigned long line_count = 0UL;
    return summary->violation_count == 0U && summary->clean_cut_cases > 0U &&
           summary->torn_program_cases > 0U && summary->torn_erase_cases > 0U &&
           summary->weak_sector_cases == 1U && summary->nested_recovery_cases == 1U &&
           stream_line_count(output, &line_count) && summary->record_count == line_count;
}

static bool campaign_records_cover_fault_models(FILE *output)
{
    return stream_contains(output, "\"fault_model\":\"clean_cut\"") &&
           stream_contains(output, "\"fault_model\":\"torn_program\"") &&
           stream_contains(output, "\"fault_model\":\"torn_erase\"") &&
           stream_contains(output, "\"fault_model\":\"weak_sector\"") &&
           stream_contains(output, "\"choice_sequence\":") &&
           stream_contains(output, "nested recovery");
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

/* A library wrapper that counts store puts and mounts. It can fail one put or one mount, and it can
 * hide every value from the instance of one mount, without touching the flash. The counters are per
 * test and reset by reset_wrapped_faults; number 0 selects nothing. */
struct wrapped_adapter {
    const struct scan_target *inner;
    void *inner_adapter;
    unsigned mount_number;
};

static unsigned wrapped_put_count;
static unsigned wrapped_fail_put_number;
static unsigned wrapped_mount_count;
static unsigned wrapped_fail_mount_number;
static unsigned wrapped_empty_mount_number;
static unsigned wrapped_skip_put_number;

static void reset_wrapped_faults(unsigned fail_put_number, unsigned fail_mount_number,
                                 unsigned empty_mount_number)
{
    wrapped_put_count = 0U;
    wrapped_fail_put_number = fail_put_number;
    wrapped_mount_count = 0U;
    wrapped_fail_mount_number = fail_mount_number;
    wrapped_empty_mount_number = empty_mount_number;
    wrapped_skip_put_number = 0U;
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
                                   .remove = wrapped_remove,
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
    const bool first_summary_valid = campaign_counts_are_valid(&first_summary, first_output);
    const bool records_valid = campaign_records_cover_fault_models(first_output);
    const bool outputs_equal = streams_equal(first_output, second_output);
    // cppcheck-suppress nullPointerOutOfResources
    const int second_close_status = fclose(second_output);
    // cppcheck-suppress nullPointerOutOfResources
    const int first_close_status = fclose(first_output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, first_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, second_status);
    TEST_ASSERT_EQUAL_UINT64(first_summary.record_count, second_summary.record_count);
    TEST_ASSERT_TRUE(first_summary_valid);
    TEST_ASSERT_TRUE(records_valid);
    TEST_ASSERT_TRUE(outputs_equal);
    TEST_ASSERT_EQUAL_INT(0, second_close_status);
    TEST_ASSERT_EQUAL_INT(0, first_close_status);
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
    const bool contains_violation =
        stream_contains(output, "\"violation_rule\":\"recovery_mount_failed\"");
    const bool names_library = stream_contains(output, "LittleFS");
    const int close_status = fclose(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_TRUE(contains_violation);
    TEST_ASSERT_FALSE(names_library);
    TEST_ASSERT_EQUAL_INT(0, close_status);
}

/* Runs the wrapped LittleFS campaign with the given faults and checks that it records exactly one
 * violation, whose record contains `needle`. */
static void assert_single_violation_with(unsigned fail_put_number, unsigned fail_mount_number,
                                         unsigned empty_mount_number, const char *needle)
{
    const struct scan_config config = littlefs_config();
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    reset_wrapped_faults(fail_put_number, fail_mount_number, empty_mount_number);
    const enum scan_status status = scan_run_campaign(&wrapped_target, &config, output, &summary);
    const bool contains_needle = stream_contains(output, needle);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_TRUE(contains_needle);
}

/* Mount 1 is the recovery mount of the first cut case and mount 2 its second cold mount. A second
 * mount that fails after the first succeeded is a divergence of two opens of one image. */
static void test_campaign_reports_a_failed_second_mount_as_mount_divergence(void)
{
    assert_single_violation_with(0U, 2U, 0U, "\"violation_rule\":\"mount_divergence\"");
}

/* The instance of mount 2 finds no value where the recovery mount of the same case found one. */
static void test_campaign_reports_a_second_mount_that_loses_the_value(void)
{
    assert_single_violation_with(0U, 0U, 2U,
                                 "\"violation_rule\":\"mount_divergence\",\"details\":\"second "
                                 "cold mount differs from the first\"");
}

/* Puts 1 and 2 belong to the measurement case and puts 3 and 4 to the first cut case. Put 5 is that
 * case's write probe after recovery. */
static void test_campaign_reports_a_rejected_write_probe(void)
{
    assert_single_violation_with(5U, 0U, 0U, "\"violation_rule\":\"recovery_not_writable\"");
}

/* Whether some line of `stream` equals `expected`, newline included. */
static bool stream_has_line(FILE *stream, const char *expected)
{
    char line[8192];
    bool found = false;
    if (stream == NULL || fseek(stream, 0L, SEEK_SET) != 0) {
        return false;
    }
    while (fgets(line, sizeof(line), stream) != NULL) {
        if (strcmp(line, expected) == 0) {
            found = true;
        }
    }
    return found && ferror(stream) == 0;
}

/* Counts the lines of `stream` that begin with `prefix`. */
static unsigned long stream_count_lines_with_prefix(FILE *stream, const char *prefix)
{
    char line[8192];
    unsigned long count = 0UL;
    const size_t prefix_length = strlen(prefix);
    if (stream == NULL || fseek(stream, 0L, SEEK_SET) != 0) {
        return 0UL;
    }
    while (fgets(line, sizeof(line), stream) != NULL) {
        if (strncmp(line, prefix, prefix_length) == 0) {
            ++count;
        }
    }
    return count;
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
    const bool has_expected_line = stream_has_line(output, expected_line);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    assert_retry_campaign_counts(&summary);
    TEST_ASSERT_TRUE(has_expected_line);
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
    unsigned long line_count = 0UL;
    const bool lines_counted = stream_line_count(output, &line_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    assert_retry_campaign_counts(&summary);
    TEST_ASSERT_TRUE(lines_counted);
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
    RUN_TEST(test_campaign_rejects_missing_arguments);
    RUN_TEST(test_campaign_rejects_geometry_the_library_cannot_use);
    RUN_TEST(test_campaign_rejects_geometry_whose_choice_count_overflows);
    RUN_TEST(test_campaign_reports_update_rejected_without_power_cut);
    RUN_TEST(test_campaign_details_do_not_name_the_library);
    RUN_TEST(test_campaign_reports_a_failed_second_mount_as_mount_divergence);
    RUN_TEST(test_campaign_reports_a_second_mount_that_loses_the_value);
    RUN_TEST(test_campaign_reports_a_rejected_write_probe);
    return UNITY_END();
}
