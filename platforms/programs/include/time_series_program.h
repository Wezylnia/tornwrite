#ifndef PLATFORM_PROGRAMS_TIME_SERIES_PROGRAM_H
#define PLATFORM_PROGRAMS_TIME_SERIES_PROGRAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv/series.h>
#include <flashkv/time_port.h>

/* The time-series program, which every RTOS platform and the Zephyr application run on their flash
 * with their own clock. It erases the flash and waits, then its first boot writes records. A reboot
 * starts the clock at the newest time of the series and opens the series again, and then writes
 * records. The program reads every record back in order. */

#define TIME_SERIES_RECORDS_PER_BOOT    4U
#define TIME_SERIES_TOTAL_RECORDS       (2U * TIME_SERIES_RECORDS_PER_BOOT)
#define TIME_SERIES_PAYLOAD_BYTES       4U
#define TIME_SERIES_READ_CAPACITY_BYTES 64U
/* The delay before the first boot writes, which gives its records times above zero. */
#define TIME_SERIES_FIRST_BOOT_DELAY_MS 10U

/* The clock and the delay of the platform. start_clock starts the clock at base_ms and fills
 * time_out with a time port that reads it. wait_ms waits for at least milliseconds. Both receive
 * clock_context unchanged. When exact_record_times is true, the clock reads the same time at two
 * reads with no wait between them, so the time of each record is the time read just before its
 * append. When it is false, the clock may move between those reads, and the record times are only
 * bounded. */
struct time_series_hooks {
    void *clock_context;
    void (*start_clock)(void *clock_context, uint64_t base_ms, struct fkv_time_port *time_out);
    void (*wait_ms)(void *clock_context, uint32_t milliseconds);
    bool exact_record_times;
};

/* The state of one run. The caller allocates it; on a board it lives in static memory. */
struct time_series_program {
    const struct fkv_flash_port *port;
    const struct time_series_hooks *hooks;
    struct fkv_series series;
    struct fkv_time_port time_port;
    uint8_t payload[TIME_SERIES_PAYLOAD_BYTES];
    uint8_t read_data[TIME_SERIES_READ_CAPACITY_BYTES];
    /* The time read just before each record's append, when the clock's reads are exact. */
    uint64_t record_time_ms[TIME_SERIES_TOTAL_RECORDS];
};

/* Runs the program on the flash behind port, which it erases first. port and hooks must outlive the
 * run. Returns NULL when every step passed, and otherwise the name of the first step that failed.
 */
const char *time_series_run(struct time_series_program *program, const struct fkv_flash_port *port,
                            const struct time_series_hooks *hooks);

#endif
