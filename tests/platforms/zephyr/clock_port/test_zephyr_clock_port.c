#include <stdint.h>

#include <flashkv/time_port.h>
#include <flashkv_zephyr/zephyr_clock.h>
#include <unity.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "posix_board_if.h"

/* The clock port of the Zephyr module on native_sim. native_sim advances the uptime only while
 * threads sleep, and a sleep advances it by the kernel's own steps, which can be longer than the
 * sleep. So each test reads the uptime with k_uptime_get around its sleep, and expects the clock to
 * show its base plus the uptime that the sleep advanced. The run ends with the status of the tests.
 */

static struct flashkv_zephyr_clock clock;
static struct fkv_time_port time_port;

void setUp(void)
{
}

void tearDown(void)
{
}

/* Reads the time of the port, which must succeed. */
static uint64_t read_time_ms(void)
{
    uint64_t time_ms = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, time_port.now_ms(time_port.context, &time_ms));
    return time_ms;
}

static void test_clock_port_starts_at_its_base(void)
{
    flashkv_zephyr_clock_start(&clock, 5000U, &time_port);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(5000), read_time_ms());
}

static void test_clock_port_counts_the_uptime_since_its_start(void)
{
    const int64_t start_uptime_ms = k_uptime_get();
    int64_t slept_ms = 0;

    flashkv_zephyr_clock_start(&clock, 5000U, &time_port);
    k_msleep(25);
    slept_ms = k_uptime_get() - start_uptime_ms;
    TEST_ASSERT_EQUAL_UINT64((UINT64_C(5000) + (uint64_t)slept_ms), read_time_ms());
}

static void test_clock_port_restart_returns_to_the_new_base(void)
{
    int64_t slept_ms = 0;

    flashkv_zephyr_clock_start(&clock, 5000U, &time_port);
    k_msleep(25);
    flashkv_zephyr_clock_start(&clock, 0U, &time_port);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0), read_time_ms());

    const int64_t restart_uptime_ms = k_uptime_get();
    k_msleep(7);
    slept_ms = k_uptime_get() - restart_uptime_ms;
    TEST_ASSERT_EQUAL_UINT64((uint64_t)slept_ms, read_time_ms());
}

/* A base above 2^32 keeps all its bits, so the time is not truncated to 32 bits. */
static void test_clock_port_keeps_a_base_above_32_bits(void)
{
    const int64_t start_uptime_ms = k_uptime_get();
    int64_t slept_ms = 0;

    flashkv_zephyr_clock_start(&clock, UINT64_C(1) << 40, &time_port);
    k_msleep(3);
    slept_ms = k_uptime_get() - start_uptime_ms;
    TEST_ASSERT_EQUAL_UINT64((UINT64_C(1) << 40) + (uint64_t)slept_ms, read_time_ms());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clock_port_starts_at_its_base);
    RUN_TEST(test_clock_port_counts_the_uptime_since_its_start);
    RUN_TEST(test_clock_port_restart_returns_to_the_new_base);
    RUN_TEST(test_clock_port_keeps_a_base_above_32_bits);
    const int failures = UNITY_END();
    printk(failures == 0 ? "clock-port: PASS\n" : "clock-port: FAIL tests\n");
    posix_exit(failures == 0 ? 0 : 1);
    return 0;
}
