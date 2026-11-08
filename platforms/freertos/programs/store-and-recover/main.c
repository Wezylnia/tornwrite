#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <decimal_text.h>
#include <flashkv/flashkv.h>
#include <stack_margin.h>
#include <store_recover.h>
#include <task.h>

#include "board.h"

/* Runs the store-and-recover program of platforms/programs in a FreeRTOS task on the board's flash,
 * prints its result on the console, and ends the run with its status. */

/* The stack of the store task, in bytes, and its priority. On the ESP32 board the stack peaks at
 * 2008 bytes in a normal run and at 2232 bytes when an interrupt lands at its deepest point,
 * because an interrupt saves its frame on the stack of the task that it interrupts. The stack is
 * 16384 bytes on every board. The kernel counts a stack in units of StackType_t: one byte on the
 * ESP32 and one four-byte word on the ARM boards. */
#define STORE_TASK_STACK_BYTES 16384U
#define STORE_TASK_PRIORITY    2U

static struct store_recover program;
static struct fkv_flash_port port;

/* Reports whether the store task kept a quarter of its stack free. The kernel's high-water mark
 * holds the least free space of the task so far, in units of StackType_t. */
static bool stack_has_margin(void)
{
    const size_t free_bytes = (size_t)uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);

    return stack_margin_holds(free_bytes, STORE_TASK_STACK_BYTES);
}

/* Prints "store-and-recover: acknowledged operation <count>" on the console, once for each
 * operation of the workload that returns OK. */
static void print_acknowledgement(uint32_t operations_acknowledged)
{
    char digits[DECIMAL_TEXT_BYTES];

    console_put_string("store-and-recover: acknowledged operation ");
    console_put_string(decimal_text_format(operations_acknowledged, digits));
    console_put_string("\n");
}

static void store_task(void *parameters)
{
    (void)parameters;
    port = board_flash_port();
    program.acknowledge = print_acknowledgement;
    program.has_stack_margin = stack_has_margin;
    semihosting_exit(store_recover_run(&program, &port, console_put_string));
    for (;;) {
    }
}

/* Starts the console and the store task, then the scheduler. The scheduler does not return; if it
 * does, the run ends as a failure. */
int main(void)
{
    console_init();
    if (xTaskCreate(store_task, "store", STORE_TASK_STACK_BYTES / sizeof(StackType_t), NULL,
                    STORE_TASK_PRIORITY, NULL) != pdPASS) {
        console_put_string("store-and-recover: FAIL task\n");
        semihosting_exit(1U);
    }
    vTaskStartScheduler();
    console_put_string("store-and-recover: FAIL scheduler\n");
    semihosting_exit(1U);
    return 0;
}
