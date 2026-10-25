#include <FreeRTOS.h>
#include <task.h>

#include "board.h"

/* Starts the console and the store task, then the scheduler. The scheduler does not return; if it
 * does, the run ends as a failure. */
int main(void)
{
    console_init();
    if (xTaskCreate(store_task, "store", STORE_TASK_STACK_WORDS, NULL, STORE_TASK_PRIORITY, NULL) !=
        pdPASS) {
        console_put_string("store and recover: FAIL task\n");
        semihosting_exit(1U);
    }
    vTaskStartScheduler();
    console_put_string("store and recover: FAIL scheduler\n");
    semihosting_exit(1U);
    return 0;
}
