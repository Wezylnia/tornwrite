#ifndef TICK_CLOCK_H
#define TICK_CLOCK_H

#include <stdint.h>

/* A millisecond clock on a tick counter that wraps modulo 2^32, as the tick counter of an RTOS
 * does. Each read adds the ticks since the last read, modulo 2^32, to the ticks counted before. A
 * read must therefore come at least once in every 2^32 ticks for the count to be exact. The time is
 * base_ms plus the counted ticks converted at ticks_per_second. */
struct tick_clock {
    uint32_t ticks_per_second;
    uint32_t last_ticks;
    uint64_t counted_ticks;
    uint64_t base_ms;
};

/* Starts clock at base_ms, with current_ticks as the tick count at the start. It discards the ticks
 * counted before. clock must not be NULL, and ticks_per_second must be above 0. */
void tick_clock_start(struct tick_clock *clock, uint32_t ticks_per_second, uint32_t current_ticks,
                      uint64_t base_ms);

/* Returns the time in whole milliseconds at the tick count current_ticks, and records that read.
 * A read changes clock, so a clock has one reader, or its reads are made under the store lock.
 * clock must not be NULL, and it must have been started. */
uint64_t tick_clock_now_ms(struct tick_clock *clock, uint32_t current_ticks);

#endif
