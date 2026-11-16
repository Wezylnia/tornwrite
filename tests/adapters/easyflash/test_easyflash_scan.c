/* Tests of the EasyFlash scan target: the one layout it takes, the binding that only one instance
 * holds, and the start that a remount performs over an existing image. Each test releases its
 * instance before it ends, so the tests run in one process. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
    return UNITY_END();
}
