#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <unity.h>

#include "flashkv/status.h"
#include "flashkv/time_port.h"
#include "series_time.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static enum fkv_status fixed_clock(void *context, uint64_t *time_ms_out)
{
    *time_ms_out = *(uint64_t *)context;
    return FKV_OK;
}

static enum fkv_status failing_clock(void *context, uint64_t *time_ms_out)
{
    (void)context;
    *time_ms_out = UINT64_C(999);
    return FKV_CLOCK_ERROR;
}

static void test_series_time_read_returns_the_time_of_the_port(void)
{
    uint64_t now = UINT64_C(1730000000123);
    const struct fkv_time_port port = {&now, fixed_clock};
    uint64_t time_ms = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_time_now(&port, &time_ms));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1730000000123), time_ms);
}

static void test_series_time_read_returns_the_clock_error_and_leaves_the_time_unchanged(void)
{
    const struct fkv_time_port port = {NULL, failing_clock};
    uint64_t time_ms = UINT64_C(77);

    TEST_ASSERT_EQUAL(FKV_CLOCK_ERROR, fkv_series_time_now(&port, &time_ms));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(77), time_ms);
}

static void test_series_time_read_refuses_a_port_without_a_clock(void)
{
    const struct fkv_time_port port = {NULL, NULL};
    uint64_t time_ms = UINT64_C(77);

    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_series_time_now(&port, &time_ms));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(77), time_ms);
}

static void test_series_time_append_accepts_a_time_equal_to_the_newest(void)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_time_check_append(UINT64_C(1000), UINT64_C(1000)));
}

static void test_series_time_append_accepts_a_later_time(void)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_time_check_append(UINT64_C(1000), UINT64_C(1001)));
}

static void test_series_time_append_refuses_a_time_one_millisecond_before_the_newest(void)
{
    TEST_ASSERT_EQUAL(FKV_OUT_OF_ORDER,
                      fkv_series_time_check_append(UINT64_C(1000), UINT64_C(999)));
}

static void test_series_time_append_compares_the_full_range_of_the_time(void)
{
    TEST_ASSERT_EQUAL(FKV_OUT_OF_ORDER, fkv_series_time_check_append(UINT64_MAX, UINT64_MAX - 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_time_check_append(UINT64_MAX, UINT64_MAX));
}

static void test_series_time_retention_cutoff_is_the_time_less_the_period(void)
{
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(4000),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(1000)));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(4999)));
    TEST_ASSERT_EQUAL_UINT64(
        UINT64_C(1729996400123),
        fkv_series_time_retention_cutoff(UINT64_C(1730000000123), UINT64_C(3600000)));
}

static void test_series_time_retention_cutoff_is_zero_when_retention_is_off(void)
{
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(0)));
}

static void test_series_time_retention_cutoff_is_zero_when_the_period_reaches_time_zero(void)
{
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(5000)));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(5001)));
}

static void test_series_time_retention_cutoff_at_the_top_of_the_range(void)
{
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX - 1U,
                             fkv_series_time_retention_cutoff(UINT64_MAX, UINT64_C(1)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_series_time_read_returns_the_time_of_the_port);
    RUN_TEST(test_series_time_read_returns_the_clock_error_and_leaves_the_time_unchanged);
    RUN_TEST(test_series_time_read_refuses_a_port_without_a_clock);
    RUN_TEST(test_series_time_append_accepts_a_time_equal_to_the_newest);
    RUN_TEST(test_series_time_append_accepts_a_later_time);
    RUN_TEST(test_series_time_append_refuses_a_time_one_millisecond_before_the_newest);
    RUN_TEST(test_series_time_append_compares_the_full_range_of_the_time);
    RUN_TEST(test_series_time_retention_cutoff_is_the_time_less_the_period);
    RUN_TEST(test_series_time_retention_cutoff_is_zero_when_retention_is_off);
    RUN_TEST(test_series_time_retention_cutoff_is_zero_when_the_period_reaches_time_zero);
    RUN_TEST(test_series_time_retention_cutoff_at_the_top_of_the_range);
    return UNITY_END();
}
