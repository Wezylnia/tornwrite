#ifndef FLASHKV_ZEPHYR_CLOCK_H
#define FLASHKV_ZEPHYR_CLOCK_H

#include <stdint.h>

#include <flashkv/time_port.h>

/* A millisecond clock on k_uptime_get. The clock keeps the uptime at its start, and its time is
 * base_ms plus the uptime elapsed since the start. The uptime is 64 bits, so the time does not
 * wrap. */
struct flashkv_zephyr_clock {
    int64_t start_uptime_ms;
    uint64_t base_ms;
};

/* Starts clock at base_ms, at the current uptime, and fills time_out with a time port that reads
 * it. A second call restarts clock at its new base. clock must outlive the port, and neither
 * argument may be NULL. */
void flashkv_zephyr_clock_start(struct flashkv_zephyr_clock *clock, uint64_t base_ms,
                                struct fkv_time_port *time_out);

#endif
