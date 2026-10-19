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

/* A pass-through target that counts the library instances it creates, destroys and mounts. A mount
 * can be made to fail, or to return success without touching the flash. */
struct counting_adapter {
    void *inner_adapter;
};

enum counting_mount_mode { COUNTING_MOUNT_FORWARD, COUNTING_MOUNT_FAIL, COUNTING_MOUNT_SKIP };

static unsigned create_calls;
static unsigned destroy_calls;
static unsigned mount_calls;
static enum counting_mount_mode mount_mode;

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
    if (mount_mode == COUNTING_MOUNT_FAIL) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (mount_mode == COUNTING_MOUNT_SKIP) {
        return SCAN_STATUS_OK;
    }
    return littlefs_scan_target()->mount(adapter->inner_adapter);
}

static struct kv_store counting_as_store(void *pointer)
{
    struct counting_adapter *adapter = pointer;
    return littlefs_scan_target()->as_store(adapter->inner_adapter);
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

void setUp(void)
{
}

void tearDown(void)
{
}

/* A power cut during the update must be followed by a cold restart: the instance that was running
 * is destroyed, the flash is reopened, and a new instance is created and mounted. The case then
 * destroys that new instance. For one clean cut at the first update operation this is exactly two
 * creations, two destructions and one mount after the cut. */
static void test_clean_cut_restarts_the_library_cold(void)
{
    const struct scan_campaign campaign = {
        .target = &counting_target,
        .geometry = {.sector_size_bytes = 256U,
                     .sector_count = 8U,
                     .read_unit_bytes = 16U,
                     .program_unit_bytes = 16U},
    };
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    create_calls = 0U;
    destroy_calls = 0U;
    mount_calls = 0U;
    mount_mode = COUNTING_MOUNT_FORWARD;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_clean_target(&campaign, stream, UINT64_C(0x20261018),
                                                            1U, 0U, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT(2U, create_calls);
    TEST_ASSERT_EQUAL_UINT(2U, destroy_calls);
    TEST_ASSERT_EQUAL_UINT(1U, mount_calls);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Returns nonzero when the whole stream contains `needle`. The stream must fit the buffer, which
 * the test asserts, so no record can be missed by truncation. */
static int stream_contains(FILE *stream, const char *needle)
{
    static char buffer[1U << 16];
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    const long size = ftell(stream);
    TEST_ASSERT_TRUE(size >= 0L && (size_t)size < sizeof(buffer));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t length = fread(buffer, 1U, (size_t)size, stream);
    TEST_ASSERT_EQUAL_UINT(length, (size_t)size);
    buffer[length] = '\0';
    return strstr(buffer, needle) != NULL;
}

/* Runs the nested recovery case for seed 0x20261018 with the given first-mount behavior. */
static void run_nested_recovery_with_mount_mode(enum counting_mount_mode mode,
                                                struct scan_summary *summary, FILE *stream)
{
    const struct scan_campaign campaign = {
        .target = &counting_target,
        .geometry = {.sector_size_bytes = 256U,
                     .sector_count = 8U,
                     .read_unit_bytes = 16U,
                     .program_unit_bytes = 16U},
    };
    mount_mode = mode;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_nested_recovery_case(&campaign, stream,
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
    TEST_ASSERT_TRUE(stream_contains(stream, "\"violation_rule\":\"recovery_mount_failed\""));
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
    TEST_ASSERT_TRUE(stream_contains(stream, "\"violation_rule\":\"recovery_cut_not_observed\""));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clean_cut_restarts_the_library_cold);
    RUN_TEST(test_nested_mount_failure_without_a_cut_is_recorded_as_recovery_failure);
    RUN_TEST(test_nested_mount_success_without_a_cut_is_recorded_as_not_observed);
    return UNITY_END();
}
