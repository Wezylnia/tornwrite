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

/* The keys and values that the start-up tests write or remove by hand. The altered reading is the
 * value 2112, 0x0840, of sequence 3, whose expected value is 2111 (0x083F). */
static const char missing_event_key[] = "event/00000004";
static const char stray_event_key[] = "event/00000020";
static const char reading_three_key[] = "sensor/00000003";
static const uint8_t altered_reading[] = {0x40U, 0x08U, 0x00U, 0x00U};

static void record_cycles_below(uint32_t count)
{
    for (uint32_t sequence = 0U; sequence < count; ++sequence) {
        TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_record_cycle(&store, sequence));
    }
}

/* Asserts that a report still holds the values 7, 7 and true, which a test gives it before a call
 * that fails. */
static void assert_report_holds_distinctive_values(const struct sample_iot_start_up_report *report)
{
    TEST_ASSERT_EQUAL_UINT64(7U, report->readings_recovered);
    TEST_ASSERT_EQUAL_UINT64(7U, report->events_recovered);
    TEST_ASSERT_TRUE(report->last_event_missing);
}

static void test_start_up_check_of_empty_store_finds_no_readings(void)
{
    struct sample_iot_start_up_report report = {7U, 7U, true};

    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_check_start_up(&store, &report));
    TEST_ASSERT_EQUAL_UINT64(0U, report.readings_recovered);
    TEST_ASSERT_EQUAL_UINT64(0U, report.events_recovered);
    TEST_ASSERT_FALSE(report.last_event_missing);
}

static void test_start_up_check_of_complete_run_finds_all_readings_and_events(void)
{
    struct sample_iot_start_up_report report = {0U, 0U, true};

    record_cycles_below(SAMPLE_IOT_CYCLE_COUNT);
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_check_start_up(&store, &report));
    TEST_ASSERT_EQUAL_UINT64(24U, report.readings_recovered);
    TEST_ASSERT_EQUAL_UINT64(6U, report.events_recovered);
    TEST_ASSERT_FALSE(report.last_event_missing);
}

static void test_start_up_check_with_missing_last_event_reports_it(void)
{
    struct sample_iot_start_up_report report = {0U, 0U, false};

    record_cycles_below(5U);
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_delete(&store, (const uint8_t *)missing_event_key,
                                             sizeof(missing_event_key) - 1U));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_check_start_up(&store, &report));
    TEST_ASSERT_EQUAL_UINT64(5U, report.readings_recovered);
    TEST_ASSERT_EQUAL_UINT64(1U, report.events_recovered);
    TEST_ASSERT_TRUE(report.last_event_missing);
}

static void test_start_up_check_with_altered_reading_is_corrupt(void)
{
    struct sample_iot_start_up_report report = {7U, 7U, true};

    record_cycles_below(4U);
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_put(&store, (const uint8_t *)reading_three_key,
                                          sizeof(reading_three_key) - 1U, altered_reading,
                                          sizeof(altered_reading)));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_CORRUPT, sample_iot_check_start_up(&store, &report));
    assert_report_holds_distinctive_values(&report);
}

static void test_start_up_check_with_reading_after_a_gap_is_corrupt(void)
{
    struct sample_iot_start_up_report report = {7U, 7U, true};

    record_cycles_below(3U);
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_OK, sample_iot_record_cycle(&store, 5U));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_CORRUPT, sample_iot_check_start_up(&store, &report));
    assert_report_holds_distinctive_values(&report);
}

static void test_start_up_check_with_missing_earlier_event_is_corrupt(void)
{
    struct sample_iot_start_up_report report = {7U, 7U, true};

    record_cycles_below(9U);
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_delete(&store, (const uint8_t *)missing_event_key,
                                             sizeof(missing_event_key) - 1U));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_CORRUPT, sample_iot_check_start_up(&store, &report));
    assert_report_holds_distinctive_values(&report);
}

static void test_start_up_check_with_stray_event_is_corrupt(void)
{
    struct sample_iot_start_up_report report = {7U, 7U, true};

    record_cycles_below(4U);
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_put(&store, (const uint8_t *)stray_event_key,
                                          sizeof(stray_event_key) - 1U,
                                          (const uint8_t *)"sample recorded", 15U));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_CORRUPT, sample_iot_check_start_up(&store, &report));
    assert_report_holds_distinctive_values(&report);
}

static void test_start_up_check_of_closed_store_is_store_error(void)
{
    struct sample_iot_start_up_report report = {7U, 7U, true};

    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_STORE_ERROR,
                          sample_iot_check_start_up(&store, &report));
    assert_report_holds_distinctive_values(&report);
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_open(&store, &port));
}

static void test_start_up_check_with_no_store_or_no_report_is_invalid_argument(void)
{
    struct sample_iot_start_up_report report = {0U, 0U, false};

    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_INVALID_ARGUMENT,
                          sample_iot_check_start_up(NULL, &report));
    TEST_ASSERT_EQUAL_INT(SAMPLE_IOT_STATUS_INVALID_ARGUMENT,
                          sample_iot_check_start_up(&store, NULL));
}

static void test_resume_sequence_is_last_recovered_reading_or_zero(void)
{
    const struct sample_iot_start_up_report nothing = {0U, 0U, false};
    const struct sample_iot_start_up_report one = {1U, 1U, false};
    const struct sample_iot_start_up_report five = {5U, 1U, true};
    const struct sample_iot_start_up_report complete = {24U, 6U, false};

    TEST_ASSERT_EQUAL_UINT32(0U, sample_iot_resume_sequence(&nothing));
    TEST_ASSERT_EQUAL_UINT32(0U, sample_iot_resume_sequence(&one));
    TEST_ASSERT_EQUAL_UINT32(4U, sample_iot_resume_sequence(&five));
    TEST_ASSERT_EQUAL_UINT32(23U, sample_iot_resume_sequence(&complete));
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
    RUN_TEST(test_start_up_check_of_empty_store_finds_no_readings);
    RUN_TEST(test_start_up_check_of_complete_run_finds_all_readings_and_events);
    RUN_TEST(test_start_up_check_with_missing_last_event_reports_it);
    RUN_TEST(test_start_up_check_with_altered_reading_is_corrupt);
    RUN_TEST(test_start_up_check_with_reading_after_a_gap_is_corrupt);
    RUN_TEST(test_start_up_check_with_missing_earlier_event_is_corrupt);
    RUN_TEST(test_start_up_check_with_stray_event_is_corrupt);
    RUN_TEST(test_start_up_check_of_closed_store_is_store_error);
    RUN_TEST(test_start_up_check_with_no_store_or_no_report_is_invalid_argument);
    RUN_TEST(test_resume_sequence_is_last_recovered_reading_or_zero);
    return UNITY_END();
}
