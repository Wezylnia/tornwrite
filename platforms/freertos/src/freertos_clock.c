#include <stdint.h>

#include <FreeRTOS.h>
#include <flashkv/status.h>
#include <flashkv/time_port.h>
#include <task.h>
#include <tick_clock.h>

#include "board.h"

/* The tick clock counts modulo 2^32, so the kernel's tick count must be exactly 32 bits wide. */
_Static_assert(sizeof(TickType_t) == sizeof(uint32_t),
               "TickType_t must be 32 bits wide, because the tick clock counts modulo 2^32");

/* Reads the tick counter of the kernel into the tick clock in the context and returns its time. */
static enum fkv_status freertos_now_ms(void *context, uint64_t *time_ms_out)
{
    struct tick_clock *clock = context;

    *time_ms_out = tick_clock_now_ms(clock, (uint32_t)xTaskGetTickCount());
    return FKV_OK;
}

void freertos_clock_start(struct tick_clock *clock, uint64_t base_ms,
                          struct fkv_time_port *time_out)
{
    tick_clock_start(clock, (uint32_t)configTICK_RATE_HZ, (uint32_t)xTaskGetTickCount(), base_ms);
    time_out->context = clock;
    time_out->now_ms = freertos_now_ms;
}
