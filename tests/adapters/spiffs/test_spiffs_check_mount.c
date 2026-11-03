/* Tests of the SPIFFS configuration whose mounts run SPIFFS_check (spiffs_kv_create_with_check).
 * Its mount runs the library's own mount first and the check after it, so a cut among the library's
 * operations behaves as in the default configuration, and a cut among the check's operations fails
 * the mount with the status that spiffs_kv_check_status maps.
 *
 * No test through the adapter returns these statuses of SPIFFS_check: NOT_CONFIGURED and
 * NOT_MOUNTED, which the adapter's configuration and its mount rule out before the check runs;
 * NOT_A_FS and the other lookup-scan statuses, which the library's own mount runs first on the same
 * image (spiffs_hydrogen.c 132); and the SPIFFS_ERR_CHECK_* findings, which SPIFFS_check overwrites
 * in each of its sub-checks (spiffs_hydrogen.c 1098 to 1115), so they never reach its caller.
 * test_check_status_maps_each_status_that_the_check_returns maps all of them directly. */

#include <stdbool.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <spiffs_kv/spiffs_kv.h>
#include <unity.h>

#include "spiffs_kv_internal.h"

/* The flash operations that the check takes after the library's mount on the comparison geometry
 * with the formatted image of these tests: 35 for each of the 16 blocks, measured by the test. The
 * check's passes (spiffs_check.c 475 to 973, spiffs_nucleus.c 348) read every block's erase counter
 * and the lookup entries and page headers of its pages. */
#define CHECK_MOUNT_OPERATIONS 560U

/* The flash operations of a default mount of the formatted image: the library's mount alone. */
#define LIBRARY_MOUNT_OPERATIONS 48U

static struct fsim_device *test_device;
static struct spiffs_kv *test_adapter;
static struct choice_driver *test_choices;

void setUp(void)
{
}

void tearDown(void)
{
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    if (test_choices != NULL) {
        choice_driver_destroy(test_choices);
        test_choices = NULL;
    }
}

/* The common comparison geometry: 16 sectors of 4096 bytes, programmed one byte at a time. */
static enum fsim_status create_test_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    return fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device);
}

static enum spiffs_kv_status create_adapter(bool check_on_mount)
{
    return check_on_mount ? spiffs_kv_create_with_check(test_device, &test_adapter)
                          : spiffs_kv_create(test_device, &test_adapter);
}

static uint64_t operation_count(void)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    return stats.operation_count;
}

/* Formats the device with the default configuration and releases the adapter. */
static void format_test_image(void)
{
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_adapter(false));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_format(test_adapter));
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;
}

/* Mounts the formatted image with a new adapter, releases it, and returns the flash operations
 * that the mount took. */
static uint64_t mount_cost(bool check_on_mount)
{
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_adapter(check_on_mount));
    const uint64_t before = operation_count();
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_mount(test_adapter));
    const uint64_t cost = operation_count() - before;
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;
    return cost;
}

/* Arms a clean cut at the flash operation that comes `operations` operations after the present
 * one: that operation does not start. */
static void arm_cut_after(uint64_t operations)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(test_device, operation_count() + operations, test_choices));
}

static void test_check_mount_of_a_formatted_image_returns_ok_and_keeps_the_value(void)
{
    static const uint8_t key[] = {0x12U, 0x34U};
    static const uint8_t value[] = {0xA1U, 0xB2U, 0xC3U};
    uint8_t output[4] = {0U};
    size_t output_length = 0U;
    struct kv_store store;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_adapter(true));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_format(test_adapter));
    store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_adapter(true));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_mount(test_adapter));
    store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT64(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
}

/* The check runs after the library's mount and costs CHECK_MOUNT_OPERATIONS flash operations more
 * than the mount alone. */
static void test_check_mount_costs_the_check_operations_after_the_library_mount(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    format_test_image();
    const uint64_t default_cost = mount_cost(false);
    const uint64_t checked_cost = mount_cost(true);
    TEST_ASSERT_EQUAL_UINT64(CHECK_MOUNT_OPERATIONS, checked_cost - default_cost);
}

/* A default mount takes LIBRARY_MOUNT_OPERATIONS flash operations and runs no check, so a cut on
 * the operation after them never reaches the mount. */
static void test_default_mount_is_not_cut_where_the_check_would_run(void)
{
    bool interrupted = true;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    format_test_image();
    TEST_ASSERT_EQUAL_UINT64(LIBRARY_MOUNT_OPERATIONS, mount_cost(false));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_adapter(false));
    arm_cut_after(LIBRARY_MOUNT_OPERATIONS + 1U);
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_mount(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_FALSE(interrupted);
}

/* A cut on the first operation of the check fails the mount with DEVICE_ERROR, and the adapter
 * stays unmounted. */
static void test_check_mount_reports_device_error_when_power_is_cut_in_the_check(void)
{
    static const uint8_t key[] = {0x12U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    bool interrupted = false;
    struct kv_store store;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    format_test_image();
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_adapter(true));
    arm_cut_after(LIBRARY_MOUNT_OPERATIONS + 1U);
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_DEVICE_ERROR, spiffs_kv_mount(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
}

/* A reopen whose check is cut returns IO_ERROR, and the store stays unmounted. */
static void test_check_reopen_reports_io_error_when_power_is_cut_in_the_check(void)
{
    static const uint8_t key[] = {0x12U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    struct kv_store store;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    format_test_image();
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_adapter(true));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_mount(test_adapter));
    store = spiffs_kv_as_store(test_adapter);
    arm_cut_after(LIBRARY_MOUNT_OPERATIONS + 1U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
}

/* Each status of the table maps to the adapter status beside it. The library's own finding codes
 * are mapped as findings, although SPIFFS_check does not return them. */
static void test_check_status_maps_each_status_that_the_check_returns(void)
{
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_check_status(SPIFFS_OK));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_DEVICE_ERROR,
                          spiffs_kv_check_status(SPIFFS_ERR_INTERNAL));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_LIBRARY_ERROR,
                          spiffs_kv_check_status(SPIFFS_ERR_NOT_CONFIGURED));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_LIBRARY_ERROR,
                          spiffs_kv_check_status(SPIFFS_ERR_NOT_MOUNTED));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_LIBRARY_ERROR,
                          spiffs_kv_check_status(SPIFFS_ERR_NOT_A_FS));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_LIBRARY_ERROR,
                          spiffs_kv_check_status(SPIFFS_ERR_NOT_FOUND));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_LIBRARY_ERROR,
                          spiffs_kv_check_status(SPIFFS_ERR_CHECK_OBJ_ID_MISM));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_LIBRARY_ERROR,
                          spiffs_kv_check_status(SPIFFS_ERR_CHECK_SPIX_MISM));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_LIBRARY_ERROR,
                          spiffs_kv_check_status(SPIFFS_ERR_CHECK_FLAGS_BAD));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_check_mount_of_a_formatted_image_returns_ok_and_keeps_the_value);
    RUN_TEST(test_check_mount_costs_the_check_operations_after_the_library_mount);
    RUN_TEST(test_default_mount_is_not_cut_where_the_check_would_run);
    RUN_TEST(test_check_mount_reports_device_error_when_power_is_cut_in_the_check);
    RUN_TEST(test_check_reopen_reports_io_error_when_power_is_cut_in_the_check);
    RUN_TEST(test_check_status_maps_each_status_that_the_check_returns);
    return UNITY_END();
}
