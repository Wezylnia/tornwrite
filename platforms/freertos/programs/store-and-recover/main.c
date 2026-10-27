#include <stdint.h>

#include <FreeRTOS.h>
#include <flashkv/flashkv.h>
#include <store_recover.h>
#include <task.h>

#include "board.h"

/* Runs the store-and-recover program of platforms/programs in a FreeRTOS task on the board's flash,
 * prints its result on the console, and ends the run with its status. */

/* The stack of the store task, in words, and its priority. */
#define STORE_TASK_STACK_WORDS 2048U
#define STORE_TASK_PRIORITY    2U

static struct store_recover program;
static struct fkv_flash_port port;

static void store_task(void *parameters)
{
    (void)parameters;
    port = board_flash_port();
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
