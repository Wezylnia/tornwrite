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
    test_hooks.exact_record_times = true;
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

/* Reads the time of a clock that moves on its own: each read returns the time and then moves it on
 * by one millisecond. */
static enum fkv_status advancing_now_ms(void *context, uint64_t *time_ms_out)
{
    struct scripted_clock *clock = context;

    *time_ms_out = clock->now_ms;
    clock->now_ms += 1U;
    return FKV_OK;
}

/* Starts a clock that moves on its own, as advancing_now_ms reads it. */
static void advancing_start_clock(void *clock_context, uint64_t base_ms,
                                  struct fkv_time_port *time_out)
{
    struct scripted_clock *clock = clock_context;

    clock->now_ms = base_ms;
    time_out->context = clock;
    time_out->now_ms = advancing_now_ms;
}

/* Fails every read of the clock, and returns 0 as the time. */
static enum fkv_status failing_now_ms(void *context, uint64_t *time_ms_out)
{
    (void)context;
    *time_ms_out = UINT64_C(0);
    return FKV_CLOCK_ERROR;
}

/* Starts a clock whose reads fail. */
static void failing_start_clock(void *clock_context, uint64_t base_ms,
                                struct fkv_time_port *time_out)
{
    scripted_start_clock(clock_context, base_ms, time_out);
    time_out->now_ms = failing_now_ms;
}

/* A wait that moves the clock one millisecond less than it is asked to wait. */
static void scripted_wait_ms_one_short(void *clock_context, uint32_t milliseconds)
{
    struct scripted_clock *clock = clock_context;

    clock->now_ms += milliseconds - 1U;
}

/* A wait that does not move the clock. */
static void scripted_wait_ms_standing_still(void *clock_context, uint32_t milliseconds)
{
    (void)clock_context;
    (void)milliseconds;
}

/* A clock that stands still on each wait reads 0 for the first record, below the delay, as a clock
 * whose reads return its base does. The first record time check fails. */
static void test_time_series_run_fails_at_first_record_time_when_the_clock_stands_still(void)
{
    struct time_series_hooks standing_hooks = test_hooks;

    standing_hooks.wait_ms = scripted_wait_ms_standing_still;
    standing_hooks.exact_record_times = false;
    TEST_ASSERT_EQUAL_STRING("first record time", run_program(&standing_hooks, 0U));
}

/* The first record must be at least the delay: a wait one millisecond short of it fails the check.
 */
static void test_time_series_run_fails_at_first_record_time_one_millisecond_below_the_delay(void)
{
    struct time_series_hooks short_hooks = test_hooks;

    short_hooks.wait_ms = scripted_wait_ms_one_short;
    TEST_ASSERT_EQUAL_STRING("first record time", run_program(&short_hooks, 0U));
}

/* With exact record times, a clock that moves between the read before an append and the append
 * gives a record a time other than the one read before it. */
static void test_time_series_run_fails_at_record_time_when_the_clock_moves_between_reads(void)
{
    struct time_series_hooks moving_hooks = test_hooks;

    moving_hooks.start_clock = advancing_start_clock;
    TEST_ASSERT_EQUAL_STRING("record time", run_program(&moving_hooks, 0U));
}

/* Without exact record times, the same clock passes, because the record times are only bounded. */
static void test_time_series_run_passes_without_exact_times_when_the_clock_moves_between_reads(void)
{
    struct time_series_hooks moving_hooks = test_hooks;

    moving_hooks.start_clock = advancing_start_clock;
    moving_hooks.exact_record_times = false;
    TEST_ASSERT_NULL(run_program(&moving_hooks, 0U));
}

/* A failed clock read ends the run at the read of the record time. */
static void test_time_series_run_fails_at_clock_read_when_the_clock_read_fails(void)
{
    struct time_series_hooks failing_hooks = test_hooks;

    failing_hooks.start_clock = failing_start_clock;
    TEST_ASSERT_EQUAL_STRING("clock read", run_program(&failing_hooks, 0U));
}

/* The sixteen sectors of the device are erased by calls 1 to 16, so call 17 is the first call of
 * the first boot's open. */
static void test_time_series_run_fails_at_open_when_the_first_open_call_fails(void)
{
    TEST_ASSERT_EQUAL_STRING("open", run_program(&test_hooks, 17U));
}

/* The calls of a passing run are these: the erases 1 to 16, the first boot's open 17 to 48, the
 * first boot's appends 49 to 54, the reboot's open 55 to 136, and the reboot's appends 137 to 140.
 * Call 141 is the first read of the check of the records. */
static void test_time_series_run_fails_at_read_when_the_first_read_of_the_check_fails(void)
{
    TEST_ASSERT_EQUAL_STRING("read", run_program(&test_hooks, 141U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_time_series_run_fails_at_open_when_the_first_open_call_fails);
    RUN_TEST(test_time_series_run_fails_at_read_when_the_first_read_of_the_check_fails);
    RUN_TEST(test_time_series_run_passes_when_the_clock_moves_forward);
    RUN_TEST(test_time_series_run_fails_at_append_when_the_clock_restarts_below_the_newest_time);
    RUN_TEST(test_time_series_run_fails_at_erase_when_the_first_erase_fails);
    RUN_TEST(test_time_series_run_fails_when_any_flash_call_fails);
    RUN_TEST(test_time_series_run_fails_at_first_record_time_when_the_clock_stands_still);
    RUN_TEST(test_time_series_run_fails_at_first_record_time_one_millisecond_below_the_delay);
    RUN_TEST(test_time_series_run_fails_at_record_time_when_the_clock_moves_between_reads);
    RUN_TEST(test_time_series_run_passes_without_exact_times_when_the_clock_moves_between_reads);
    RUN_TEST(test_time_series_run_fails_at_clock_read_when_the_clock_read_fails);
    return UNITY_END();
}
