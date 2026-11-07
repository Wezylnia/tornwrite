#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <time_series_program.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"
#include "inexact_assertions.h"

/* The time-series program on the host, on a flashsim device of 16 sectors of 4096 bytes, through a
 * port that counts the flash calls and can fail one of them, with a scripted clock. The clock reads
 * the time that its start gave it, and it moves only when the program waits. A run that passes
 * returns NULL. A run whose step fails returns the name of that step.
 *
 * The steps "record order", "record data", "read past the last record" and "newest time after
 * reboot" are not reached by any input here. The engine returns the records that the program
 * wrote, in order and with their data, and its open finds the newest time that the program left on
 * the device. These steps guard against a store that does not do so. */

#define MESSAGE_BYTES 64U

/* The scripted clock: the time that its start and waits have left it at. */
struct scripted_clock {
    uint64_t now_ms;
};

static struct fsim_device *test_device;
static struct time_series_program test_program;
static struct scripted_clock test_clock;
static struct failing_port_state test_port_state;
static struct time_series_hooks test_hooks;

static enum fkv_status scripted_now_ms(void *context, uint64_t *time_ms_out)
{
    const struct scripted_clock *clock = context;

    *time_ms_out = clock->now_ms;
    return FKV_OK;
}

/* Starts the clock at base_ms. */
static void scripted_start_clock(void *clock_context, uint64_t base_ms,
                                 struct fkv_time_port *time_out)
{
    struct scripted_clock *clock = clock_context;

    clock->now_ms = base_ms;
    time_out->context = clock;
    time_out->now_ms = scripted_now_ms;
}

/* Starts the clock at 0 whatever base_ms is, as a clock that restarts at 0 does. */
static void scripted_start_clock_from_zero(void *clock_context, uint64_t base_ms,
                                           struct fkv_time_port *time_out)
{
    (void)base_ms;
    scripted_start_clock(clock_context, 0U, time_out);
}

static void scripted_wait_ms(void *clock_context, uint32_t milliseconds)
{
    struct scripted_clock *clock = clock_context;

    clock->now_ms += milliseconds;
}

void setUp(void)
{
    test_device = fixture_create_device();
    test_clock.now_ms = 0U;
    test_hooks.clock_context = &test_clock;
    test_hooks.start_clock = scripted_start_clock;
    test_hooks.wait_ms = scripted_wait_ms;
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Runs the program on the device of the test through hooks, with the flash call numbered
 * fail_call_number failed, or no call failed when it is 0. Returns the step that failed, or NULL.
 */
static const char *run_program(const struct time_series_hooks *hooks, size_t fail_call_number)
{
    struct fkv_flash_port device = {0};
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &device));
    port = failing_port_wrap(&test_port_state, &device);
    test_port_state.fail_call_number = fail_call_number;
    test_clock.now_ms = 0U;
    return time_series_run(&test_program, &port, hooks);
}

/* The first boot waits for the delay, and the reboot starts the clock at the newest time of the
 * series, which is that delay, so the clock stops at the delay. */
static void test_time_series_run_passes_when_the_clock_moves_forward(void)
{
    TEST_ASSERT_NULL(run_program(&test_hooks, 0U));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(10), test_clock.now_ms);
}

/* A clock that restarts at 0 on the reboot reads below the newest time of the series, and the
 * engine refuses the append of a record stamped with that time. */
static void test_time_series_run_fails_at_append_when_the_clock_restarts_below_the_newest_time(void)
{
    struct time_series_hooks restarting_hooks = test_hooks;

    restarting_hooks.start_clock = scripted_start_clock_from_zero;
    TEST_ASSERT_EQUAL_STRING("append", run_program(&restarting_hooks, 0U));
}

/* The first flash call of a run is the erase of the first sector. */
static void test_time_series_run_fails_at_erase_when_the_first_erase_fails(void)
{
    TEST_ASSERT_EQUAL_STRING("erase", run_program(&test_hooks, 1U));
}

/* Each flash call of a passing run, failed in turn on a new device, fails the run. */
static void test_time_series_run_fails_when_any_flash_call_fails(void)
{
    size_t call_count = 0U;
    char message[MESSAGE_BYTES];

    TEST_ASSERT_NULL(run_program(&test_hooks, 0U));
    call_count = test_port_state.calls;
    ASSERT_CLASS_REACHED(call_count);
    for (size_t call_number = 1U; call_number <= call_count; ++call_number) {
        fsim_device_destroy(test_device);
        test_device = fixture_create_device();
        (void)snprintf(message, sizeof(message), "flash call %zu did not fail the run",
                       call_number);
        ASSERT_INVARIANT(run_program(&test_hooks, call_number) != NULL, message);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_time_series_run_passes_when_the_clock_moves_forward);
    RUN_TEST(test_time_series_run_fails_at_append_when_the_clock_restarts_below_the_newest_time);
    RUN_TEST(test_time_series_run_fails_at_erase_when_the_first_erase_fails);
    RUN_TEST(test_time_series_run_fails_when_any_flash_call_fails);
    return UNITY_END();
}
