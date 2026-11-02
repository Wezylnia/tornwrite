#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <sample_iot/sample_iot.h>
#include <unity.h>

/* The sample application on a simulated flash of the comparison geometry. The expected readings are
 * derived by hand from the formula of sample_iot.c: 2000 + (sequence * 37) mod 500 centi-degrees.
 */

static const struct fsim_geometry sample_geometry = {
    .sector_size_bytes = 4096U,
    .sector_count = 16U,
    .read_unit_bytes = 1U,
    .program_unit_bytes = 1U,
};

static struct fsim_device *device;
static struct fkv_flash_port port;
static struct fkv_store store;

void setUp(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&sample_geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
    memset(&store, 0, sizeof(store));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_open(&store, &port));
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_close(&store));
    fsim_device_destroy(device);
}

static void test_record_cycle_of_sequence_zero_stores_its_reading_and_an_event(void)
{
    uint32_t temperature_centi_c = 0U;
    size_t event_count = 0U;

    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_record_cycle(&store, 0U));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK,
                          sample_iot_read_reading(&store, 0U, &temperature_centi_c));
    TEST_ASSERT_EQUAL_UINT32(2000U, temperature_centi_c);
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_count_events(&store, &event_count));
    TEST_ASSERT_EQUAL_UINT64(1U, event_count);
}

static void test_record_cycle_of_sequence_one_stores_no_event(void)
{
    uint32_t temperature_centi_c = 0U;
    size_t event_count = 0U;

    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_record_cycle(&store, 0U));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_record_cycle(&store, 1U));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK,
                          sample_iot_read_reading(&store, 1U, &temperature_centi_c));
    TEST_ASSERT_EQUAL_UINT32(2037U, temperature_centi_c);
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_count_events(&store, &event_count));
    TEST_ASSERT_EQUAL_UINT64(1U, event_count);
}

static void test_reading_below_the_span_is_not_reduced(void)
{
    uint32_t temperature_centi_c = 0U;

    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_record_cycle(&store, 13U));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK,
                          sample_iot_read_reading(&store, 13U, &temperature_centi_c));
    TEST_ASSERT_EQUAL_UINT32(2481U, temperature_centi_c);
}

static void test_reading_at_the_span_boundary_wraps_to_its_remainder(void)
{
    uint32_t temperature_centi_c = 0U;

    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_record_cycle(&store, 14U));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK,
                          sample_iot_read_reading(&store, 14U, &temperature_centi_c));
    TEST_ASSERT_EQUAL_UINT32(2018U, temperature_centi_c);
}

static void test_setting_reads_back_the_value_that_was_stored(void)
{
    char value[16] = {0};
    size_t length = 0U;

    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_store_setting(&store, "period_s", "60"));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_read_setting(&store, "period_s", value,
                                                                        sizeof(value), &length));
    TEST_ASSERT_EQUAL_UINT64(2U, length);
    TEST_ASSERT_EQUAL_STRING("60", value);
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_NOT_FOUND,
                          sample_iot_read_setting(&store, "device", value, sizeof(value), &length));
}

static void test_readings_and_events_survive_close_and_reopen(void)
{
    uint32_t temperature_centi_c = 0U;
    size_t event_count = 0U;

    for (uint32_t sequence = 0U; sequence < 8U; ++sequence) {
        TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_record_cycle(&store, sequence));
    }
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_open(&store, &port));

    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK,
                          sample_iot_read_reading(&store, 7U, &temperature_centi_c));
    TEST_ASSERT_EQUAL_UINT32(2259U, temperature_centi_c);
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_count_events(&store, &event_count));
    TEST_ASSERT_EQUAL_UINT64(2U, event_count);
}

static void test_reading_of_an_absent_sequence_is_not_found(void)
{
    uint32_t temperature_centi_c = 0U;

    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_NOT_FOUND,
                          sample_iot_read_reading(&store, 99U, &temperature_centi_c));
}

static void test_record_cycle_with_no_store_is_invalid_argument(void)
{
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_INVALID_ARGUMENT, sample_iot_record_cycle(NULL, 0U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_record_cycle_of_sequence_zero_stores_its_reading_and_an_event);
    RUN_TEST(test_record_cycle_of_sequence_one_stores_no_event);
    RUN_TEST(test_reading_below_the_span_is_not_reduced);
    RUN_TEST(test_reading_at_the_span_boundary_wraps_to_its_remainder);
    RUN_TEST(test_setting_reads_back_the_value_that_was_stored);
    RUN_TEST(test_readings_and_events_survive_close_and_reopen);
    RUN_TEST(test_reading_of_an_absent_sequence_is_not_found);
    RUN_TEST(test_record_cycle_with_no_store_is_invalid_argument);
    return UNITY_END();
}
