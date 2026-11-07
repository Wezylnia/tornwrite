#include <stdint.h>

#include <tick_clock.h>
#include <unity.h>

/* The tick clock of platforms/programs/src/tick_clock.c. The kernel counts ticks modulo 2^32, so
 * the tests cross that wrap. */

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_tick_clock_reports_the_base_plus_the_ticks_counted(void)
{
    struct tick_clock clock;

    /* At 1000 ticks per second, 1000 ticks after the base of 5000 ms is 1000 ms later. */
    tick_clock_start(&clock, 1000U, 100U, UINT64_C(5000));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(5000), tick_clock_now_ms(&clock, 100U));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(6000), tick_clock_now_ms(&clock, 1100U));
}

static void test_tick_clock_converts_ticks_at_the_tick_rate(void)
{
    struct tick_clock clock;

    /* At 100 ticks per second, 250 ticks are 2500 ms. */
    tick_clock_start(&clock, 100U, 0U, UINT64_C(0));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(2500), tick_clock_now_ms(&clock, 250U));
}

static void test_tick_clock_counts_one_tick_below_the_wrap_boundary(void)
{
    struct tick_clock clock;

    /* The tick count goes from 0xFFFFFFFE to 0xFFFFFFFF, which is one tick and no wrap. */
    tick_clock_start(&clock, 1000U, 0xFFFFFFFEU, UINT64_C(0));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1), tick_clock_now_ms(&clock, 0xFFFFFFFFU));
}

static void test_tick_clock_counts_one_tick_across_the_wrap_boundary(void)
{
    struct tick_clock clock;

    /* The tick count goes from 0xFFFFFFFF to 0, which is one tick across the wrap. */
    tick_clock_start(&clock, 1000U, 0xFFFFFFFFU, UINT64_C(0));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1), tick_clock_now_ms(&clock, 0U));
}

static void test_tick_clock_counts_ticks_that_cross_the_wrap_as_one_interval(void)
{
    struct tick_clock clock;

    /* From 0xFFFFFFF0 to 0x00000010 is 0x20 = 32 ticks across the wrap. */
    tick_clock_start(&clock, 1000U, 0xFFFFFFF0U, UINT64_C(0));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(32), tick_clock_now_ms(&clock, 0x00000010U));
}

static void test_tick_clock_keeps_counting_after_more_than_one_wrap(void)
{
    struct tick_clock clock;

    /* The reads come at 0x00000000, 0x80000000 and 0x7FFFFFFF. Each read follows the last by less
     * than one wrap, so every interval is counted. The first two intervals are 2^31 ticks, and the
     * third is 0xFFFFFFFF ticks. The second read passes 2^32 ticks, and the third passes 2^33. The
     * two wraps are at the first and the third read. */
    tick_clock_start(&clock, 1000U, 0x80000000U, UINT64_C(0));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(2147483648), tick_clock_now_ms(&clock, 0x00000000U));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(4294967296), tick_clock_now_ms(&clock, 0x80000000U));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(8589934591), tick_clock_now_ms(&clock, 0x7FFFFFFFU));
}

static void test_tick_clock_start_discards_the_ticks_counted_before(void)
{
    struct tick_clock clock;

    tick_clock_start(&clock, 1000U, 0U, UINT64_C(0));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(700), tick_clock_now_ms(&clock, 700U));
    tick_clock_start(&clock, 1000U, 700U, UINT64_C(9000));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(9000), tick_clock_now_ms(&clock, 700U));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(9400), tick_clock_now_ms(&clock, 1100U));
}

/* At 1024 ticks per second a tick is 0.9765625 ms, so each conversion is truncated, not rounded: 3
 * ticks are 2 ms, and 1000 ticks are 976 ms. The reads accumulate on one clock. */
static void test_tick_clock_truncates_the_time_at_a_rate_that_does_not_divide_1000(void)
{
    struct tick_clock clock;

    tick_clock_start(&clock, 1024U, 0U, UINT64_C(0));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(2), tick_clock_now_ms(&clock, 3U));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(976), tick_clock_now_ms(&clock, 1000U));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(999), tick_clock_now_ms(&clock, 1023U));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1000), tick_clock_now_ms(&clock, 1024U));
}

/* At 1 tick per second, each tick is one whole second. */
static void test_tick_clock_counts_whole_seconds_at_the_smallest_rate(void)
{
    struct tick_clock clock;

    tick_clock_start(&clock, 1U, 0U, UINT64_C(0));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1000), tick_clock_now_ms(&clock, 1U));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(3000), tick_clock_now_ms(&clock, 3U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tick_clock_truncates_the_time_at_a_rate_that_does_not_divide_1000);
    RUN_TEST(test_tick_clock_counts_whole_seconds_at_the_smallest_rate);
    RUN_TEST(test_tick_clock_reports_the_base_plus_the_ticks_counted);
    RUN_TEST(test_tick_clock_converts_ticks_at_the_tick_rate);
    RUN_TEST(test_tick_clock_counts_one_tick_below_the_wrap_boundary);
    RUN_TEST(test_tick_clock_counts_one_tick_across_the_wrap_boundary);
    RUN_TEST(test_tick_clock_counts_ticks_that_cross_the_wrap_as_one_interval);
    RUN_TEST(test_tick_clock_keeps_counting_after_more_than_one_wrap);
    RUN_TEST(test_tick_clock_start_discards_the_ticks_counted_before);
    return UNITY_END();
}
