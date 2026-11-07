#include <stdint.h>

#include <FreeRTOS.h>
#include <task.h>
#include <tick_clock.h>
#include <time_series_program.h>

#include "board.h"

/* Runs the time-series program on the board's flash in a FreeRTOS task, with the tick counter of
 * the kernel as its clock. The program prints its result on the console and ends the run with its
 * status. */

/* The stack of the series task, in words, and its priority. */
#define SERIES_TASK_STACK_WORDS 2048U
#define SERIES_TASK_PRIORITY    2U

static struct fkv_flash_port port;
static struct time_series_program program;
static struct tick_clock clock;

static void start_clock(void *clock_context, uint64_t base_ms, struct fkv_time_port *time_out)
{
    freertos_clock_start(clock_context, base_ms, time_out);
}

static void wait_ms(void *clock_context, uint32_t milliseconds)
{
    (void)clock_context;
    vTaskDelay(pdMS_TO_TICKS(milliseconds));
}

/* The tick count of the kernel moves between the reads of the program, so the record times are
 * bounds. */
static const struct time_series_hooks hooks = {.clock_context = &clock,
                                               .start_clock = start_clock,
                                               .wait_ms = wait_ms,
                                               .exact_record_times = false};

static void series_task(void *parameters)
{
    const char *failed_step;

    (void)parameters;
    port = board_flash_port();
    failed_step = time_series_run(&program, &port, &hooks);
    if (failed_step != NULL) {
        console_put_string("time-series-clock: FAIL ");
        console_put_string(failed_step);
        console_put_string("\n");
        semihosting_exit(1U);
    }
    console_put_string("time-series-clock: PASS\n");
    semihosting_exit(0U);
    for (;;) {
    }
}

/* Starts the console and the series task, then the scheduler. The scheduler does not return; if it
 * does, the run ends as a failure. */
int main(void)
{
    console_init();
    if (xTaskCreate(series_task, "series", SERIES_TASK_STACK_WORDS, NULL, SERIES_TASK_PRIORITY,
                    NULL) != pdPASS) {
        console_put_string("time-series-clock: FAIL task\n");
        semihosting_exit(1U);
    }
    vTaskStartScheduler();
    console_put_string("time-series-clock: FAIL scheduler\n");
    semihosting_exit(1U);
    return 0;
}
