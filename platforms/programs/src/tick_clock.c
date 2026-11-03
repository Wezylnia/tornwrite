#include <stdint.h>

#include <tick_clock.h>

#define MILLISECONDS_PER_SECOND 1000U

void tick_clock_start(struct tick_clock *clock, uint32_t ticks_per_second, uint32_t current_ticks,
                      uint64_t base_ms)
{
    clock->ticks_per_second = ticks_per_second;
    clock->last_ticks = current_ticks;
    clock->counted_ticks = 0U;
    clock->base_ms = base_ms;
}

uint64_t tick_clock_now_ms(struct tick_clock *clock, uint32_t current_ticks)
{
    /* The subtraction of two 32-bit tick counts wraps modulo 2^32, so an interval across the wrap
     * is counted once. */
    clock->counted_ticks += current_ticks - clock->last_ticks;
    clock->last_ticks = current_ticks;
    return clock->base_ms +
           ((clock->counted_ticks * MILLISECONDS_PER_SECOND) / clock->ticks_per_second);
}
