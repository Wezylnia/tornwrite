#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <flashkv/flashkv.h>
#include <store_recover.h>
#include <task.h>

#include "board.h"

/* Runs the store-and-recover program of platforms/programs in a FreeRTOS task on the board's flash,
 * prints its result on the console, and ends the run with its status. */

/* The stack of the store task, in words, and its priority. An interrupt saves its frame on the
 * stack of the task that it interrupts, and the run's peak use is about half of this size. */
#define STORE_TASK_STACK_WORDS 4096U
#define STORE_TASK_PRIORITY    2U

static struct store_recover program;
static struct fkv_flash_port port;

/* The count of an acknowledged operation has at most ten decimal digits, and the buffer holds the
 * terminating zero too. */
#define DECIMAL_BUFFER_BYTES 11U

/* Prints "store-and-recover: acknowledged operation <count>" on the console, once for each
 * operation of the workload that returns OK. */
static void print_acknowledgement(uint32_t operations_acknowledged)
{
    char digits[DECIMAL_BUFFER_BYTES];
    size_t index = DECIMAL_BUFFER_BYTES - 1U;
    uint32_t value = operations_acknowledged;

    digits[index] = '\0';
    do {
        index -= 1U;
        digits[index] = (char)('0' + (value % 10U));
        value /= 10U;
    } while (value != 0U);
    console_put_string("store-and-recover: acknowledged operation ");
    console_put_string(&digits[index]);
    console_put_string("\n");
}

static void store_task(void *parameters)
{
    (void)parameters;
    port = board_flash_port();
    program.acknowledge = print_acknowledgement;
    semihosting_exit(store_recover_run(&program, &port, console_put_string));
    for (;;) {
    }
}

/* Starts the console and the store task, then the scheduler. The scheduler does not return; if it
 * does, the run ends as a failure. */
int main(void)
{
    console_init();
    if (xTaskCreate(store_task, "store", STORE_TASK_STACK_WORDS, NULL, STORE_TASK_PRIORITY, NULL) !=
        pdPASS) {
        console_put_string("store-and-recover: FAIL task\n");
        semihosting_exit(1U);
    }
    vTaskStartScheduler();
    console_put_string("store-and-recover: FAIL scheduler\n");
    semihosting_exit(1U);
    return 0;
}
