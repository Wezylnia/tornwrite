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
    (void)time_ms_out;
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_series_time_read_returns_the_time_of_the_port);
    RUN_TEST(test_series_time_read_returns_the_clock_error_and_leaves_the_time_unchanged);
    RUN_TEST(test_series_time_read_refuses_a_port_without_a_clock);
    return UNITY_END();
}
