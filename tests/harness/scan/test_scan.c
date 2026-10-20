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

/* A library wrapper that counts store puts and mounts, and can fail one put or one mount, without
 * touching the flash. The counters are per test and reset by reset_wrapped_faults. */
struct wrapped_adapter {
    const struct scan_target *inner;
    void *inner_adapter;
};

static unsigned wrapped_put_count;
static unsigned wrapped_fail_put_number;
static unsigned wrapped_mount_count;
static unsigned wrapped_fail_mount_number;

static void reset_wrapped_faults(unsigned fail_put_number, unsigned fail_mount_number)
{
    wrapped_put_count = 0U;
    wrapped_fail_put_number = fail_put_number;
    wrapped_mount_count = 0U;
    wrapped_fail_mount_number = fail_mount_number;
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
    const struct kv_store store = adapter->inner->as_store(adapter->inner_adapter);
    return store.put(store.context, key, key_length_bytes, value, value_length_bytes);
}

static enum kv_status wrapped_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                  uint8_t *value, size_t value_capacity_bytes,
                                  size_t *value_length_out)
{
    struct wrapped_adapter *adapter = context;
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

static void test_campaign_writes_deterministic_replayable_jsonl(void)
{
    struct scan_summary first_summary = {0};
    struct scan_summary second_summary = {0};
    FILE *first_output = tmpfile();
    FILE *second_output = tmpfile();
    if (first_output == NULL || second_output == NULL) {
        if (first_output != NULL) {
            (void)fclose(first_output);
        }
        if (second_output != NULL) {
            (void)fclose(second_output);
        }
        TEST_FAIL_MESSAGE("tmpfile failed");
        return;
    }
    const struct scan_config config = littlefs_config();
    const enum scan_status first_status =
        scan_run_campaign(littlefs_scan_target(), &config, first_output, &first_summary);
    const enum scan_status second_status =
        scan_run_campaign(littlefs_scan_target(), &config, second_output, &second_summary);
    const bool first_summary_valid = campaign_counts_are_valid(&first_summary, first_output);
    const bool records_valid = campaign_records_cover_fault_models(first_output);
    const bool outputs_equal = streams_equal(first_output, second_output);
    const int second_close_status = fclose(second_output);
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
    reset_wrapped_faults(4U, 0U);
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
    reset_wrapped_faults(0U, 1U);
    const enum scan_status status = scan_run_campaign(&wrapped_target, &config, output, &summary);
    const bool contains_violation =
        stream_contains(output, "\"violation_rule\":\"recovery_mount_failed\"");
    const bool names_library = stream_contains(output, "LittleFS");
    const int close_status = fclose(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_TRUE(summary.violation_count > 0U);
    TEST_ASSERT_TRUE(contains_violation);
    TEST_ASSERT_FALSE(names_library);
    TEST_ASSERT_EQUAL_INT(0, close_status);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_campaign_writes_deterministic_replayable_jsonl);
    RUN_TEST(test_campaign_rejects_missing_arguments);
    RUN_TEST(test_campaign_rejects_geometry_the_library_cannot_use);
    RUN_TEST(test_campaign_rejects_geometry_whose_choice_count_overflows);
    RUN_TEST(test_campaign_reports_update_rejected_without_power_cut);
    RUN_TEST(test_campaign_details_do_not_name_the_library);
    return UNITY_END();
}
