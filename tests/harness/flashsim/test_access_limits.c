#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <unity.h>

/* A device of two sectors of eight bytes, with units of two bytes, so that the first and the last
 * unit of the device are at its two ends. */
static const struct fsim_geometry limits_geometry = {
    .sector_size_bytes = 8U,
    .sector_count = 2U,
    .read_unit_bytes = 2U,
    .program_unit_bytes = 2U,
};

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_read_accepts_the_first_and_the_last_unit_and_the_whole_device(void)
{
    static const uint8_t erased_device[16] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                              0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                              0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t first_unit[2] = {0U, 0U};
    uint8_t last_unit[2] = {0U, 0U};
    uint8_t whole[16] = {0U};
    struct fsim_device *device = NULL;
    if (fsim_device_create(&limits_geometry, &fsim_profile_generic_nor, &device) !=
        FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the limits device cannot be created");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, first_unit, sizeof(first_unit)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 14U, last_unit, sizeof(last_unit)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, whole, sizeof(whole)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(erased_device, first_unit, sizeof(first_unit));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(erased_device, last_unit, sizeof(last_unit));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(erased_device, whole, sizeof(whole));
    fsim_device_destroy(device);
}

static void test_read_refuses_a_span_that_ends_past_the_device(void)
{
    uint8_t buffer[4] = {0xA5U, 0xA5U, 0xA5U, 0xA5U};
    static const uint8_t untouched[4] = {0xA5U, 0xA5U, 0xA5U, 0xA5U};
    struct fsim_device *device = NULL;
    if (fsim_device_create(&limits_geometry, &fsim_profile_generic_nor, &device) !=
        FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the limits device cannot be created");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_read(device, 16U, buffer, 2U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_read(device, 0U, buffer, 18U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_read(device, 14U, buffer, 4U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(untouched, buffer, sizeof(untouched));
    fsim_device_destroy(device);
}

static void test_program_accepts_the_last_unit_and_refuses_a_span_past_the_end(void)
{
    static const uint8_t zeros[2] = {0x00U, 0x00U};
    static const uint8_t erased_unit[2] = {0xFFU, 0xFFU};
    uint8_t readback[2] = {0U, 0U};
    struct fsim_device *device = NULL;
    if (fsim_device_create(&limits_geometry, &fsim_profile_generic_nor, &device) !=
        FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the limits device cannot be created");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 14U, zeros, sizeof(zeros)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 14U, readback, sizeof(readback)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zeros, readback, sizeof(zeros));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_program(device, 16U, erased_unit, 2U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_program(device, 14U, erased_unit, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 14U, readback, sizeof(readback)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zeros, readback, sizeof(zeros));
    fsim_device_destroy(device);
}

static void test_erase_accepts_the_last_sector_and_refuses_the_next(void)
{
    static const uint8_t zeros[2] = {0x00U, 0x00U};
    static const uint8_t erased_unit[2] = {0xFFU, 0xFFU};
    uint8_t readback[2] = {0U, 0U};
    uint64_t erase_count = 77U;
    uint64_t first_sector_count = 77U;
    struct fsim_device *device = NULL;
    if (fsim_device_create(&limits_geometry, &fsim_profile_generic_nor, &device) !=
        FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the limits device cannot be created");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 14U, zeros, sizeof(zeros)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 14U, readback, sizeof(readback)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(erased_unit, readback, sizeof(erased_unit));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 1U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(1U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 0U, &first_sector_count));
    TEST_ASSERT_EQUAL_UINT64(0U, first_sector_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_erase_sector(device, 2U));
    erase_count = 77U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_get_erase_count(device, 2U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(77U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_get_erase_count(device, 0U, NULL));
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_read_accepts_the_first_and_the_last_unit_and_the_whole_device);
    RUN_TEST(test_read_refuses_a_span_that_ends_past_the_device);
    RUN_TEST(test_program_accepts_the_last_unit_and_refuses_a_span_past_the_end);
    RUN_TEST(test_erase_accepts_the_last_sector_and_refuses_the_next);
    return UNITY_END();
}
