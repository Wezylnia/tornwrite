#include <stdint.h>

#include <FreeRTOS.h>
#include <flashkv/flashkv.h>
#include <store_recover.h>
#include <task.h>

#include "board.h"

/* Opens the store that a power cut left on the board's flash and checks it against the workload of
 * the store-and-recover program (store_recover_check_prefix). The check runs in a FreeRTOS task,
 * which prints the number of operations of the state that the store holds and ends the run. */

/* The stack of the recovery task, in words, and its priority. */
#define RECOVER_TASK_STACK_WORDS 2048U
#define RECOVER_TASK_PRIORITY    2U

/* The count of operations is printed in decimal, with at most two digits. */
#define DECIMAL_DIGITS 2U

static struct store_recover program;
static struct fkv_flash_port port;

static void print_count(uint32_t count)
{
    char text[DECIMAL_DIGITS + 1U];

    text[0] = (char)('0' + ((count / 10U) % 10U));
    text[1] = (char)('0' + (count % 10U));
    text[DECIMAL_DIGITS] = '\0';
    console_put_string((count >= 10U) ? text : &text[1]);
}

static void recover_task(void *parameters)
{
    uint32_t matched_operations = 0U;

    (void)parameters;
    port = board_flash_port();
    if (store_recover_check_prefix(&program, &port, &matched_operations) == 0U) {
        console_put_string("recover-after-power-cut: PASS matched ");
        print_count(matched_operations);
        console_put_string(" of ");
        print_count(STORE_RECOVER_OPERATION_COUNT);
        console_put_string(" operations\n");
        semihosting_exit(0U);
    }
    console_put_string("recover-after-power-cut: FAIL no state of the workload\n");
    semihosting_exit(1U);
}

/* Starts the console and the recovery task, then the scheduler. The scheduler does not return; if
 * it does, the run ends as a failure. */
int main(void)
{
    console_init();
    if (xTaskCreate(recover_task, "recover", RECOVER_TASK_STACK_WORDS, NULL, RECOVER_TASK_PRIORITY,
                    NULL) != pdPASS) {
        console_put_string("recover-after-power-cut: FAIL task\n");
        semihosting_exit(1U);
    }
    vTaskStartScheduler();
    console_put_string("recover-after-power-cut: FAIL scheduler\n");
    semihosting_exit(1U);
    return 0;
}
