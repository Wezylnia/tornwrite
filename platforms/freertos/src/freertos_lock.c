#include <stdbool.h>
#include <stddef.h>

#include <FreeRTOS.h>
#include <flashkv/lock_port.h>
#include <semphr.h>

#include "board.h"

/* The lock port of a shared store on FreeRTOS: one mutex, which raises the priority of the task
 * that holds it while a task of higher priority waits for it. */

static void mutex_take(void *context)
{
    /* A take with portMAX_DELAY ends without the mutex only when the kernel bounds the wait, so it
     * is repeated until it holds the mutex. */
    while (xSemaphoreTake((SemaphoreHandle_t)context, portMAX_DELAY) != pdTRUE) {
    }
}

static void mutex_give(void *context)
{
    /* A give fails only in a task that does not hold the mutex, and the engine gives only a mutex
     * that it took. */
    (void)xSemaphoreGive((SemaphoreHandle_t)context);
}

bool freertos_lock_create(struct fkv_lock_port *lock_out)
{
    SemaphoreHandle_t mutex = xSemaphoreCreateMutex();

    if (mutex == NULL) {
        return false;
    }
    lock_out->context = mutex;
    lock_out->acquire = mutex_take;
    lock_out->release = mutex_give;
    return true;
}
