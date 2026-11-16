/* Tests of the EasyFlash scan target: the one layout it takes, the binding that only one instance
 * holds, and the start that a remount performs over an existing image. Each test releases its
 * instance before it ends, so the tests run in one process.
 *
 * The status DEVICE_ERROR of mount and format_and_mount is reached by no cut: the library's start
 * reports no flash error, because ef_load_env returns EF_NO_ERR whatever its walks find
 * (ef_env.c:1746). So the restart of the adapter cannot fail, and the tests pin the outcome
 * instead: OK, with the device interrupted. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <easyflash_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#define TEST_SECTOR_BYTES 4096U
#define TEST_SECTOR_COUNT 16U

static const uint8_t test_key[] = {0x01U, 0x02U, 0x03U, 0x04U};
static const uint8_t test_value[] = {0x41U, 0x42U, 0x43U};
/* The choice of phase 0, which is BEFORE: the cut stops the operation before it takes effect. */
static const uint32_t cut_before_the_operation[] = {0U};

static const struct scan_target *test_target;
static struct fsim_device *test_device;
static struct fsim_device *second_device;
static void *test_instance;

void setUp(void)
{
    test_target = easyflash_scan_target();
    test_device = NULL;
    second_device = NULL;
    test_instance = NULL;
}

void tearDown(void)
{
    test_target->destroy(test_instance);
    test_instance = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    fsim_device_destroy(second_device);
    second_device = NULL;
}

static struct fsim_geometry test_geometry(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = TEST_SECTOR_BYTES,
                                           .sector_count = TEST_SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    return geometry;
}

static void create_test_device(struct fsim_device **device_out)
{
    const struct fsim_geometry geometry = test_geometry();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, device_out));
}

static void test_scan_target_is_named_easyflash(void)
{
    TEST_ASSERT_EQUAL_STRING("easyflash", test_target->name);
}

static void test_supports_only_sixteen_sectors_of_4096_bytes_read_and_programmed_one_byte(void)
{
    const struct fsim_geometry taken = test_geometry();
    struct fsim_geometry word_program = taken;
    struct fsim_geometry narrow_sectors = taken;
    struct fsim_geometry small_sectors = taken;
    struct fsim_geometry large_sectors = taken;
    word_program.program_unit_bytes = 4U;
    narrow_sectors.sector_size_bytes = 256U;
    narrow_sectors.sector_count = 8U;
    narrow_sectors.read_unit_bytes = 16U;
    narrow_sectors.program_unit_bytes = 16U;
    small_sectors.sector_size_bytes = 16384U;
    small_sectors.sector_count = 4U;
    large_sectors.sector_size_bytes = 131072U;
    large_sectors.sector_count = 7U;

    TEST_ASSERT_TRUE(test_target->supports_geometry(&taken));
    TEST_ASSERT_FALSE(test_target->supports_geometry(&word_program));
    TEST_ASSERT_FALSE(test_target->supports_geometry(&narrow_sectors));
    TEST_ASSERT_FALSE(test_target->supports_geometry(&small_sectors));
    TEST_ASSERT_FALSE(test_target->supports_geometry(&large_sectors));
}

/* Asserts that the target refuses `geometry`. */
static void assert_refused(const struct fsim_geometry *geometry)
{
    TEST_ASSERT_FALSE(test_target->supports_geometry(geometry));
}

/* Each refused geometry differs from the layout in one field only, so each conjunct of
 * easyflash_kv_supports_geometry is the only reason for its refusal. */
static void test_supports_refuses_each_single_field_change_of_the_layout(void)
{
    const struct fsim_geometry taken = test_geometry();
    struct fsim_geometry read_unit_two = taken;
    struct fsim_geometry program_unit_four = taken;
    struct fsim_geometry sector_count_fifteen = taken;
    struct fsim_geometry sector_count_seventeen = taken;
    struct fsim_geometry sector_size_below = taken;
    struct fsim_geometry sector_size_above = taken;
    struct fsim_geometry sector_size_half = taken;
    struct fsim_geometry sector_size_double = taken;
    read_unit_two.read_unit_bytes = 2U;
    program_unit_four.program_unit_bytes = 4U;
    sector_count_fifteen.sector_count = 15U;
    sector_count_seventeen.sector_count = 17U;
    sector_size_below.sector_size_bytes = 4095U;
    sector_size_above.sector_size_bytes = 4097U;
    sector_size_half.sector_size_bytes = 2048U;
    sector_size_double.sector_size_bytes = 8192U;

    TEST_ASSERT_TRUE(test_target->supports_geometry(&taken));
    assert_refused(&read_unit_two);
    assert_refused(&program_unit_four);
    assert_refused(&sector_count_fifteen);
    assert_refused(&sector_count_seventeen);
    assert_refused(&sector_size_below);
    assert_refused(&sector_size_above);
    assert_refused(&sector_size_half);
    assert_refused(&sector_size_double);
}

static void test_supports_refuses_a_null_geometry(void)
{
    TEST_ASSERT_FALSE(test_target->supports_geometry(NULL));
}

static void test_format_then_put_and_get_round_trip_through_the_target(void)
{
    create_test_device(&test_device);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->format_and_mount(test_instance));

    const struct kv_store store = test_target->as_store(test_instance);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  test_value, sizeof(test_value)));
    uint8_t value[8] = {0U};
    size_t value_length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), value,
                                                  sizeof(value), &value_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(test_value), value_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(test_value, value, sizeof(test_value));
}

/* Writes the test key and value through `store`, reads them back, and asserts both steps. */
static void assert_test_value_round_trips(const struct kv_store *store)
{
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->put(store->context, test_key, sizeof(test_key),
                                                   test_value, sizeof(test_value)));
    uint8_t value[8] = {0U};
    size_t value_length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->get(store->context, test_key, sizeof(test_key),
                                                   value, sizeof(value), &value_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(test_value), value_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(test_value, value, sizeof(test_value));
}

static void test_target_declares_a_static_binding_and_no_suspend_or_resume(void)
{
    TEST_ASSERT_TRUE(test_target->static_binding);
    TEST_ASSERT_NULL(test_target->suspend);
    TEST_ASSERT_NULL(test_target->resume);
}

/* A refused create leaves the first instance usable, and a fresh start succeeds once it is gone. */
static void test_second_instance_is_refused_while_the_first_is_alive(void)
{
    create_test_device(&test_device);
    create_test_device(&second_device);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->format_and_mount(test_instance));

    void *second_instance = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR,
                          test_target->create(second_device, &second_instance));
    TEST_ASSERT_NULL(second_instance);

    const struct kv_store first_store = test_target->as_store(test_instance);
    assert_test_value_round_trips(&first_store);
    test_target->destroy(test_instance);
    test_instance = NULL;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(second_device, &test_instance));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->format_and_mount(test_instance));
}

/* A device whose geometry the layout refuses makes create fail with DEVICE_ERROR and no adapter. */
static void test_create_refuses_an_unsupported_geometry_with_device_error(void)
{
    struct fsim_geometry word_program = test_geometry();
    word_program.program_unit_bytes = 4U;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&word_program, &fsim_profile_generic_nor, &second_device));

    void *instance = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR, test_target->create(second_device, &instance));
    TEST_ASSERT_NULL(instance);
}

/* A refused create takes no binding, so the next create on the supported layout succeeds. */
static void test_failed_create_leaves_the_binding_free(void)
{
    struct fsim_geometry word_program = test_geometry();
    word_program.program_unit_bytes = 4U;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&word_program, &fsim_profile_generic_nor, &second_device));
    void *refused_instance = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR,
                          test_target->create(second_device, &refused_instance));

    create_test_device(&test_device);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->format_and_mount(test_instance));
}

static void test_value_survives_a_remount_over_the_same_device(void)
{
    create_test_device(&test_device);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->format_and_mount(test_instance));
    const struct kv_store first_store = test_target->as_store(test_instance);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          first_store.put(first_store.context, test_key, sizeof(test_key),
                                          test_value, sizeof(test_value)));
    test_target->destroy(test_instance);
    test_instance = NULL;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->mount(test_instance));
    const struct kv_store store = test_target->as_store(test_instance);
    uint8_t value[8] = {0U};
    size_t value_length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), value,
                                                  sizeof(value), &value_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(test_value), value_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(test_value, value, sizeof(test_value));
}

/* Arms a clean cut before the next flash operation of the test device and returns the driver that
 * chose it. The caller destroys the driver after the operation. */
static struct choice_driver *arm_cut_before_the_next_operation(void)
{
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    return choices;
}

/* Erases every sector of the test device, so that the next start finds a blank image. */
static void erase_test_device(void)
{
    for (size_t sector = 0U; sector < TEST_SECTOR_COUNT; ++sector) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(test_device, sector));
    }
}

/* Asserts that the test device has stopped at a cut. */
static void assert_device_is_interrupted(void)
{
    bool interrupted = false;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
}

/* A clean cut before the first operation of a start on a blank image: the start reports no flash
 * error (ef_env.c:1759 drops the result of the default format), so mount returns OK, and the device
 * is interrupted. */
static void test_mount_returns_ok_and_interrupted_after_a_cut_in_a_blank_start(void)
{
    create_test_device(&test_device);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    erase_test_device();
    struct choice_driver *choices = arm_cut_before_the_next_operation();
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->mount(test_instance));
    choice_driver_destroy(choices);
    assert_device_is_interrupted();
}

/* A clean cut before the first operation of a start on a blank image: format_and_mount returns OK
 * and the device is interrupted, for the reason of the mount test above. */
static void test_format_and_mount_returns_ok_and_interrupted_after_a_cut_in_a_blank_start(void)
{
    create_test_device(&test_device);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    erase_test_device();
    struct choice_driver *choices = arm_cut_before_the_next_operation();
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->format_and_mount(test_instance));
    choice_driver_destroy(choices);
    assert_device_is_interrupted();
}

/* A clean cut before the first operation of a start on a formatted image: the start performs only
 * reads, and the status of a status-table read is not checked (ef_env.c:297), so mount returns OK
 * and the device is interrupted. */
static void test_mount_returns_ok_and_interrupted_after_a_cut_in_a_formatted_start(void)
{
    create_test_device(&test_device);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    struct choice_driver *choices = arm_cut_before_the_next_operation();
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->mount(test_instance));
    choice_driver_destroy(choices);
    assert_device_is_interrupted();
}

/* Copies every byte of the test device into `image`, one sector at a time. */
static void read_whole_test_device(uint8_t *image)
{
    for (size_t sector = 0U; sector < TEST_SECTOR_COUNT; ++sector) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_read(test_device, sector * TEST_SECTOR_BYTES,
                                        &image[sector * TEST_SECTOR_BYTES], TEST_SECTOR_BYTES));
    }
}

/* format_and_mount on a non-blank image restarts the library: the value stays readable, and every
 * byte of the image is the same as before the call. */
static void test_format_and_mount_leaves_the_image_and_its_value_unchanged(void)
{
    uint8_t image_before[TEST_SECTOR_BYTES * TEST_SECTOR_COUNT];
    uint8_t image_after[TEST_SECTOR_BYTES * TEST_SECTOR_COUNT];
    create_test_device(&test_device);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    const struct kv_store first_store = test_target->as_store(test_instance);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          first_store.put(first_store.context, test_key, sizeof(test_key),
                                          test_value, sizeof(test_value)));
    test_target->destroy(test_instance);
    test_instance = NULL;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->create(test_device, &test_instance));
    read_whole_test_device(image_before);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, test_target->format_and_mount(test_instance));
    const struct kv_store store = test_target->as_store(test_instance);
    uint8_t value[8] = {0U};
    size_t value_length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), value,
                                                  sizeof(value), &value_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(test_value), value_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(test_value, value, sizeof(test_value));
    read_whole_test_device(image_after);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(image_before, image_after, sizeof(image_before));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_easyflash);
    RUN_TEST(test_supports_only_sixteen_sectors_of_4096_bytes_read_and_programmed_one_byte);
    RUN_TEST(test_supports_refuses_each_single_field_change_of_the_layout);
    RUN_TEST(test_supports_refuses_a_null_geometry);
    RUN_TEST(test_format_then_put_and_get_round_trip_through_the_target);
    RUN_TEST(test_target_declares_a_static_binding_and_no_suspend_or_resume);
    RUN_TEST(test_second_instance_is_refused_while_the_first_is_alive);
    RUN_TEST(test_create_refuses_an_unsupported_geometry_with_device_error);
    RUN_TEST(test_failed_create_leaves_the_binding_free);
    RUN_TEST(test_value_survives_a_remount_over_the_same_device);
    RUN_TEST(test_mount_returns_ok_and_interrupted_after_a_cut_in_a_blank_start);
    RUN_TEST(test_format_and_mount_returns_ok_and_interrupted_after_a_cut_in_a_blank_start);
    RUN_TEST(test_mount_returns_ok_and_interrupted_after_a_cut_in_a_formatted_start);
    RUN_TEST(test_format_and_mount_leaves_the_image_and_its_value_unchanged);
    return UNITY_END();
}
