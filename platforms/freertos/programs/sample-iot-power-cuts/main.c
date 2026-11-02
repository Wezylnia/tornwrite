#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <flashkv/flashkv.h>
#include <sample_iot/sample_iot.h>
#include <task.h>

#include "board.h"

/* Runs the sample application on the board's flash in a FreeRTOS task. Each start checks the store
 * that the previous start left, prints the result, and resumes recording at the last recovered
 * reading, so that a power cut between two records loses none of the cycles. The run ends with its
 * status once every cycle is recorded. */

/* The stack of the sample task, in words, and its priority. */
#define SAMPLE_TASK_STACK_WORDS 2048U
#define SAMPLE_TASK_PRIORITY    2U
/* The time between two cycles, in milliseconds. */
#define SAMPLE_CYCLE_PERIOD_MS 150U
/* The events of the 24 cycles: one for each fourth sequence number, 0, 4, ..., 20. */
#define SAMPLE_COMPLETE_EVENT_COUNT 6U
/* The digits of the largest 32-bit decimal number. */
#define DECIMAL_DIGITS_MAX 10U

static struct fkv_store store;
static struct fkv_flash_port port;

/* Writes value to the console in decimal. */
static void put_decimal(uint32_t value)
{
    char text[DECIMAL_DIGITS_MAX + 1U];
    size_t position = DECIMAL_DIGITS_MAX;

    text[position] = '\0';
    do {
        --position;
        text[position] = (char)('0' + (value % 10U));
        value /= 10U;
    } while (value != 0U);
    console_put_string(&text[position]);
}

/* Prints the failed step and ends the run as a failure. */
static void fail_at(const char *step)
{
    console_put_string("sample-iot-power-cuts: FAIL ");
    console_put_string(step);
    console_put_string("\n");
    semihosting_exit(1U);
    for (;;) {
    }
}

/* Prints the readings and events that a start found in the store, and whether the event of the last
 * recovered reading is missing. */
static void put_start_up(const struct sample_iot_start_up_report *report)
{
    console_put_string("sample-iot-power-cuts: start-up readings=");
    put_decimal((uint32_t)report->readings_recovered);
    console_put_string(" events=");
    put_decimal((uint32_t)report->events_recovered);
    console_put_string(" last-event-missing=");
    console_put_string(report->last_event_missing ? "1" : "0");
    console_put_string(" intact\n");
}

/* Opens the store, checks it, and records the cycles that are missing. The run ends with its status
 * when every cycle is recorded and the store holds all of them. */
static void sample_task(void *parameters)
{
    struct sample_iot_start_up_report report;

    (void)parameters;
    port = board_flash_port();
    if (fkv_open(&store, &port) != FKV_OK) {
        fail_at("open");
    }
    if (sample_iot_check_start_up(&store, &report) != SAMPLE_IOT_STATUS_OK) {
        fail_at("start-up check");
    }
    put_start_up(&report);
    for (uint32_t sequence = sample_iot_resume_sequence(&report); sequence < SAMPLE_IOT_CYCLE_COUNT;
         ++sequence) {
        if (sample_iot_record_cycle(&store, sequence) != SAMPLE_IOT_STATUS_OK) {
            fail_at("record");
        }
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_CYCLE_PERIOD_MS));
    }
    if (sample_iot_check_start_up(&store, &report) != SAMPLE_IOT_STATUS_OK ||
        report.readings_recovered != SAMPLE_IOT_CYCLE_COUNT ||
        report.events_recovered != SAMPLE_COMPLETE_EVENT_COUNT || report.last_event_missing) {
        fail_at("complete check");
    }
    console_put_string("sample-iot-power-cuts: complete readings=");
    put_decimal((uint32_t)report.readings_recovered);
    console_put_string(" events=");
    put_decimal((uint32_t)report.events_recovered);
    console_put_string("\n");
    console_put_string("sample-iot-power-cuts: PASS\n");
    semihosting_exit(0U);
    for (;;) {
    }
}

/* Starts the console and the sample task, then the scheduler. The scheduler does not return; if it
 * does, the run ends as a failure. */
int main(void)
{
    console_init();
    if (xTaskCreate(sample_task, "sample", SAMPLE_TASK_STACK_WORDS, NULL, SAMPLE_TASK_PRIORITY,
                    NULL) != pdPASS) {
        fail_at("task");
    }
    vTaskStartScheduler();
    fail_at("scheduler");
    return 0;
}
