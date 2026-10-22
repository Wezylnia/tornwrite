#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"

/* Statuses that no test returns: NO_MEMORY from the adapter's allocation and from the campaign's
 * allocations, which the tests reach through no hook; DEVICE_ERROR from the flash reopen, which the
 * simulator does not fail. */

/* A pass-through target that counts the library instances it creates, destroys and mounts. Every
 * mount can be made to fail, or to return success without touching the flash. Mount number
 * `fail_mount_number` fails, and the instance of mount number `reject_puts_of_mount` rejects every
 * put; number 0 selects no mount. setUp resets the mount count and both numbers. */
struct counting_adapter {
    void *inner_adapter;
    unsigned mount_number;
};

enum counting_mount_mode { COUNTING_MOUNT_FORWARD, COUNTING_MOUNT_FAIL, COUNTING_MOUNT_SKIP };

static unsigned create_calls;
static unsigned destroy_calls;
static unsigned mount_calls;
static enum counting_mount_mode mount_mode;
static unsigned fail_mount_number;
static unsigned reject_puts_of_mount;

static enum scan_status counting_create(struct fsim_device *device, void **adapter_out)
{
    struct counting_adapter *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    const enum scan_status status = littlefs_scan_target()->create(device, &adapter->inner_adapter);
    if (status != SCAN_STATUS_OK) {
        free(adapter);
        return status;
    }
    ++create_calls;
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void counting_destroy(void *pointer)
{
    struct counting_adapter *adapter = pointer;
    ++destroy_calls;
    littlefs_scan_target()->destroy(adapter->inner_adapter);
    free(adapter);
}

static enum scan_status counting_format_and_mount(void *pointer)
{
    struct counting_adapter *adapter = pointer;
    return littlefs_scan_target()->format_and_mount(adapter->inner_adapter);
}

static enum scan_status counting_mount(void *pointer)
{
    struct counting_adapter *adapter = pointer;
    ++mount_calls;
    adapter->mount_number = mount_calls;
    if (mount_mode == COUNTING_MOUNT_FAIL || mount_calls == fail_mount_number) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (mount_mode == COUNTING_MOUNT_SKIP) {
        return SCAN_STATUS_OK;
    }
    return littlefs_scan_target()->mount(adapter->inner_adapter);
}

static struct kv_store counting_inner_store(const struct counting_adapter *adapter)
{
    return littlefs_scan_target()->as_store(adapter->inner_adapter);
}

static enum kv_status counting_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                   const uint8_t *value, size_t value_length_bytes)
{
    const struct counting_adapter *adapter = context;
    if (adapter->mount_number != 0U && adapter->mount_number == reject_puts_of_mount) {
        return KV_STATUS_IO_ERROR;
    }
    const struct kv_store store = counting_inner_store(adapter);
    return store.put(store.context, key, key_length_bytes, value, value_length_bytes);
}

static enum kv_status counting_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                   uint8_t *value, size_t value_capacity_bytes,
                                   size_t *value_length_out)
{
    const struct kv_store store = counting_inner_store(context);
    return store.get(store.context, key, key_length_bytes, value, value_capacity_bytes,
                     value_length_out);
}

static enum kv_status counting_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    const struct kv_store store = counting_inner_store(context);
    return store.remove(store.context, key, key_length_bytes);
}

static enum kv_status counting_sync(void *context)
{
    const struct kv_store store = counting_inner_store(context);
    return store.sync(store.context);
}

/* The store callback takes its context as a mutable pointer by contract. */
/* cppcheck-suppress constParameterPointer */
static enum kv_status counting_reopen(void *context)
{
    const struct kv_store store = counting_inner_store(context);
    return store.reopen(store.context);
}

static struct kv_store counting_as_store(void *pointer)
{
    const struct kv_store store = {.context = pointer,
                                   .put = counting_put,
                                   .get = counting_get,
                                   .remove = counting_remove,
                                   .sync = counting_sync,
                                   .reopen = counting_reopen};
    return store;
}

static bool counting_supports_geometry(const struct fsim_geometry *geometry)
{
    return littlefs_scan_target()->supports_geometry(geometry);
}

static const struct scan_target counting_target = {
    .name = "littlefs",
    .supports_geometry = counting_supports_geometry,
    .create = counting_create,
    .destroy = counting_destroy,
    .format_and_mount = counting_format_and_mount,
    .mount = counting_mount,
    .as_store = counting_as_store,
};

/* LittleFS in 8 sectors of 256 bytes with 16-byte read and program units. */
static const struct scan_campaign counting_campaign = {
    .target = &counting_target,
    .geometry = {.sector_size_bytes = 256U,
                 .sector_count = 8U,
                 .read_unit_bytes = 16U,
                 .program_unit_bytes = 16U},
};

void setUp(void)
{
    mount_calls = 0U;
    fail_mount_number = 0U;
    reject_puts_of_mount = 0U;
}

void tearDown(void)
{
}

/* A power cut during the update must be followed by a cold restart: the instance that was running
 * is destroyed, the flash is reopened, and a new instance is created and mounted. That instance is
 * then replaced by a second new one, which is compared with it, and the case destroys the second.
 * For one clean cut at the first update operation this is exactly three creations, three
 * destructions and two mounts after the cut. */
static void test_clean_cut_restarts_the_library_cold(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    create_calls = 0U;
    destroy_calls = 0U;
    mount_calls = 0U;
    mount_mode = COUNTING_MOUNT_FORWARD;

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_clean_target(&counting_campaign, stream, UINT64_C(0x20261018), 1U, 0U, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(3U, create_calls);
    TEST_ASSERT_EQUAL_UINT(3U, destroy_calls);
    TEST_ASSERT_EQUAL_UINT(2U, mount_calls);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Asserts that the whole stream holds `expected`, byte for byte. The stream must fit the buffer, so
 * no record can be missed by truncation. */
static void expect_stream_text(FILE *stream, const char *expected)
{
    static char buffer[1U << 16];
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    const long size = ftell(stream);
    if (size < 0L || (size_t)size >= sizeof(buffer)) {
        TEST_FAIL_MESSAGE("the stream does not fit the buffer");
    }
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t length = fread(buffer, 1U, (size_t)size, stream);
    TEST_ASSERT_EQUAL_UINT(length, (size_t)size);
    buffer[length] = '\0';
    TEST_ASSERT_EQUAL_STRING(expected, buffer);
}

/* Runs the nested recovery case for seed 0x20261018 with the given first-mount behavior. */
static void run_nested_recovery_with_mount_mode(enum counting_mount_mode mode,
                                                struct scan_summary *summary, FILE *stream)
{
    mount_mode = mode;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_nested_recovery_case(&counting_campaign, stream,
                                                                    UINT64_C(0x20261018), summary));
}

/* The first mount of a nested recovery fails before any flash operation, so the scheduled cut never
 * fires. The failure is still a recovery failure and is recorded as one. */
static void test_nested_mount_failure_without_a_cut_is_recorded_as_recovery_failure(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    run_nested_recovery_with_mount_mode(COUNTING_MOUNT_FAIL, &summary, stream);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    /* Pinned record of seed 0x20261018: clean cut at operation 30, and every mount
     * fails, so the scheduled cut is never reached. */
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littl"
                       "efs\",\"workload_seed\":539365400,\"cut_operation_index\":30,\"fault_m"
                       "odel\":\"clean_cut\",\"choice_sequence\":[0,0],\"violation_rule\":\"reco"
                       "very_mount_failed\",\"details\":\"library did not mount during recov"
                       "ery without a power cut\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A first mount that succeeds without a cut and without touching the flash leaves the scheduled cut
 * unobserved; that is recorded as such. */
static void test_nested_mount_success_without_a_cut_is_recorded_as_not_observed(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    run_nested_recovery_with_mount_mode(COUNTING_MOUNT_SKIP, &summary, stream);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    /* Pinned record of seed 0x20261018: the first recovery mount succeeds without
     * touching flash, so the scheduled cut at operation 30 is not observed. */
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littl"
                       "efs\",\"workload_seed\":539365400,\"cut_operation_index\":30,\"fault_m"
                       "odel\":\"clean_cut\",\"choice_sequence\":[0,0],\"violation_rule\":\"reco"
                       "very_cut_not_observed\",\"details\":\"the scheduled recovery cut did"
                       " not interrupt the first mount\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Runs the weak-sector case for seed 0x20261018 with the given mount behavior. */
static void run_weak_sector_with_mount_mode(enum counting_mount_mode mode,
                                            struct scan_summary *summary, FILE *stream)
{
    mount_mode = mode;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_weak_sector_case(&counting_campaign, stream,
                                                                UINT64_C(0x20261018), summary));
}

/* A library that does not mount on the weak sectors is a recovery failure of that case, not an
 * error of the campaign. */
static void test_weak_sector_mount_failure_is_recorded_as_recovery_failure(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    run_weak_sector_with_mount_mode(COUNTING_MOUNT_FAIL, &summary, stream);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    /* Pinned record of seed 0x20261018: a weak-sector case at operation 38 whose mount
     * fails with weak sectors present, so no choices are drawn. */
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littl"
                       "efs\",\"workload_seed\":539365400,\"cut_operation_index\":38,\"fault_m"
                       "odel\":\"weak_sector\",\"choice_sequence\":[],\"violation_rule\":\"recov"
                       "ery_mount_failed\",\"details\":\"library did not mount with weak sec"
                       "tors present\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The weak programs draw from a driver seeded with the workload seed, so the record holds old (0)
 * and unstable (2) program choices as well as programmed (1) ones. */
static void test_weak_sector_choices_include_old_and_unstable_bits(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    run_weak_sector_with_mount_mode(COUNTING_MOUNT_FORWARD, &summary, stream);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    /* Pinned record of seed 0x20261018: a committed weak-sector update at operation 42.
     * Its choices hold old (0), programmed (1) and unstable (2) program values, drawn
     * by the driver seeded with the workload seed. */
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littl"
                       "efs\",\"workload_seed\":539365400,\"cut_operation_index\":42,\"fault_m"
                       "odel\":\"weak_sector\",\"choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1,0,2"
                       ",1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,2,2,2,0,1,0,1,2,2,1,1,0"
                       ",1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2"
                       ",1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0,0,1,1,1,0,2"
                       ",2,0,0,0,2,1,1,2,1,2,2,2,0,2,1,0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,0,2"
                       ",0,1,0,2,0,1,1,0,2,0,2,1,1,0,1,1,0,0,0,0,0,0,0,1,0,1,0,0,0,1,1,0"
                       ",0,0,1,1,1,0,0,0,0,1,0,1,1,0,0,1,1,0,1,0,0],\"violation_rule\":nul"
                       "l,\"details\":\"update committed with weak-sector choices\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Mount 1 of the nested case is the interrupted recovery mount, mount 2 its retry, and mount 3 the
 * second cold mount. Its failure after the retry succeeded is a divergence of two opens of one
 * image. */
static void test_nested_recovery_reports_a_failed_second_mount(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    fail_mount_number = 3U;
    run_nested_recovery_with_mount_mode(COUNTING_MOUNT_FORWARD, &summary, stream);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    /* Pinned record of seed 0x20261018: the second cold mount fails after the first one
     * succeeded, a divergence of two opens of one image at operation 30. */
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littl"
                       "efs\",\"workload_seed\":539365400,\"cut_operation_index\":30,\"fault_m"
                       "odel\":\"clean_cut\",\"choice_sequence\":[0,0],\"violation_rule\":\"moun"
                       "t_divergence\",\"details\":\"second cold mount failed after the firs"
                       "t one succeeded\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Mount 1 of the weak-sector case is its mount on the weak sectors. The library rejects the update
 * there, so the store must hold a complete update state: the old value passes that check, and the
 * second mount and the write probe pass as well. */
static void test_weak_sector_rejected_update_is_checked_for_a_complete_state(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    reject_puts_of_mount = 1U;
    run_weak_sector_with_mount_mode(COUNTING_MOUNT_FORWARD, &summary, stream);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    /* Pinned record of seed 0x20261018: a weak-sector update rejected at operation 42.
     * The store keeps a complete update state, so no violation is recorded. */
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littl"
                       "efs\",\"workload_seed\":539365400,\"cut_operation_index\":42,\"fault_m"
                       "odel\":\"weak_sector\",\"choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1,0,2"
                       ",1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,2,2,2,0,1,0,1,2,2,1,1,0"
                       ",1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2"
                       ",1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0,0,1,1,1,0,2"
                       ",2,0,0,0,2,1,1,2,1,2,2,2,0,2,1,0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,0,2"
                       ",0,1,0,2,0,1,1,0,2,0,2,0,2,2,1,1,0,0,0,0,0,0,0,1,0,1,0,0,0,1,1,0"
                       ",0,0,1,1,1,0,0,0,0,1,0,1,1,0,0,1,1,0,1,0,0,0,1,1,0,1],\"violation"
                       "_rule\":null,\"details\":\"update rejected with weak-sector choices;"
                       " a complete update state remains\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A library that does not mount after the cold restart fails the recovery of that case. The failure
 * is recorded as a violation of the case, and the record is still written. */
static void test_restart_mount_failure_is_recorded_as_recovery_failure(void)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    mount_mode = COUNTING_MOUNT_FORWARD;
    fail_mount_number = 1U;

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_clean_target(&counting_campaign, stream, UINT64_C(0x20261018), 1U, 0U, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    /* Pinned record of seed 0x20261018: clean cut at operation 30, and the first mount
     * after the cold restart fails. */
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littl"
                       "efs\",\"workload_seed\":539365400,\"cut_operation_index\":30,\"fault_m"
                       "odel\":\"clean_cut\",\"choice_sequence\":[0],\"violation_rule\":\"recove"
                       "ry_mount_failed\",\"details\":\"library did not mount after interrup"
                       "tion\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clean_cut_restarts_the_library_cold);
    RUN_TEST(test_restart_mount_failure_is_recorded_as_recovery_failure);
    RUN_TEST(test_nested_mount_failure_without_a_cut_is_recorded_as_recovery_failure);
    RUN_TEST(test_nested_mount_success_without_a_cut_is_recorded_as_not_observed);
    RUN_TEST(test_weak_sector_mount_failure_is_recorded_as_recovery_failure);
    RUN_TEST(test_weak_sector_choices_include_old_and_unstable_bits);
    RUN_TEST(test_nested_recovery_reports_a_failed_second_mount);
    RUN_TEST(test_weak_sector_rejected_update_is_checked_for_a_complete_state);
    return UNITY_END();
}
