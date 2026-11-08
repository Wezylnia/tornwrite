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

/* Opens the store that a power cut left on the board's flash and checks it against the workload of
 * the store-and-recover program (store_recover_check_prefix). The check runs in a FreeRTOS task.
 * The task then checks its stack margin, prints the number of operations of the state that the
 * store holds, and ends the run. */

/* The stack of the recovery task, in bytes, and its priority. The stack has the size of the store
 * task's stack (platforms/freertos/programs/store-and-recover/main.c), and the task keeps the same
 * margin. */
#define RECOVER_TASK_STACK_BYTES 16384U
#define RECOVER_TASK_PRIORITY    2U

static struct store_recover program;
static struct fkv_flash_port port;

/* Reports whether the recovery task kept a quarter of its stack free, by the kernel's high-water
 * mark, in units of StackType_t. */
static bool stack_has_margin(void)
{
    const size_t free_bytes = (size_t)uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);

    return stack_margin_holds(free_bytes, RECOVER_TASK_STACK_BYTES);
}

static void recover_task(void *parameters)
{
    uint32_t matched_operations = 0U;
    char digits[DECIMAL_TEXT_BYTES];

    (void)parameters;
    port = board_flash_port();
    if (store_recover_check_prefix(&program, &port, &matched_operations) != 0U) {
        console_put_string("recover-after-power-cut: FAIL no state of the workload\n");
        semihosting_exit(1U);
    }
    if (!stack_has_margin()) {
        console_put_string("recover-after-power-cut: FAIL stack margin\n");
        semihosting_exit(1U);
    }
    console_put_string("recover-after-power-cut: PASS matched ");
    console_put_string(decimal_text_format(matched_operations, digits));
    console_put_string(" of ");
    console_put_string(decimal_text_format(STORE_RECOVER_OPERATION_COUNT, digits));
    console_put_string(" operations\n");
    semihosting_exit(0U);
}

/* Starts the console and the recovery task, then the scheduler. The scheduler does not return; if
 * it does, the run ends as a failure. */
int main(void)
{
    console_init();
    if (xTaskCreate(recover_task, "recover", RECOVER_TASK_STACK_BYTES / sizeof(StackType_t), NULL,
                    RECOVER_TASK_PRIORITY, NULL) != pdPASS) {
        console_put_string("recover-after-power-cut: FAIL task\n");
        semihosting_exit(1U);
    }
    vTaskStartScheduler();
    console_put_string("recover-after-power-cut: FAIL scheduler\n");
    semihosting_exit(1U);
    return 0;
}
