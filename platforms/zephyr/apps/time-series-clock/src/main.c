#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv_zephyr/flash_area_port.h>
#include <flashkv_zephyr/zephyr_clock.h>
#include <time_series_program.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/printk.h>

#include "posix_board_if.h"

/* The time-series program on native_sim: a time-series store on the simulated flash, with the clock
 * of k_uptime_get. The program prints its result and ends the process with its status. */

static struct fkv_flash_port port;
static struct flashkv_zephyr_port port_state;
static struct time_series_program program;
static struct flashkv_zephyr_clock clock;

static void start_clock(void *clock_context, uint64_t base_ms, struct fkv_time_port *time_out)
{
    flashkv_zephyr_clock_start(clock_context, base_ms, time_out);
}

static void wait_ms(void *clock_context, uint32_t milliseconds)
{
    (void)clock_context;
    k_msleep((int32_t)milliseconds);
}

/* native_sim does not move the uptime between two reads with no sleep between them, so each
 * record's time is the time read just before its append. */
static const struct time_series_hooks hooks = {.clock_context = &clock,
                                               .start_clock = start_clock,
                                               .wait_ms = wait_ms,
                                               .exact_record_times = true};

/* Opens the flash area of the store as the port of the program. Returns the name of the failed
 * step, or NULL. */
static const char *open_flash_area(void)
{
    const struct flash_area *area = NULL;

    if (flash_area_open(PARTITION_ID(flashkv_partition), &area) != 0 ||
        flashkv_zephyr_port_from_area(&port_state, area, &port) != FLASHKV_ZEPHYR_OK) {
        return "flash area";
    }
    return NULL;
}

int main(void)
{
    const char *failed_step = open_flash_area();

    if (failed_step == NULL) {
        failed_step = time_series_run(&program, &port, &hooks);
    }
    if (failed_step != NULL) {
        printk("time-series-clock: FAIL %s\n", failed_step);
        posix_exit(1);
    }
    printk("time-series-clock: PASS\n");
    posix_exit(0);
    return 0;
}
