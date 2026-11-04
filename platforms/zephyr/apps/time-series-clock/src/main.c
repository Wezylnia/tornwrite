#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv/series.h>
#include <flashkv_zephyr/flash_area_port.h>
#include <flashkv_zephyr/zephyr_clock.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/printk.h>

#include "posix_board_if.h"

/* The time-series program on native_sim: a time-series store on the simulated flash, with the clock
 * of k_uptime_get. The first boot writes records. A reboot restarts the clock at 0 and opens the
 * series again, and then writes records. Each boot starts the clock, opens the series, and starts
 * the clock again at the time of the newest record, so the records that follow are not earlier than
 * the ones before. The program reads every record back in order, prints its result, and ends the
 * process with its status. */

#define RECORDS_PER_BOOT    4U
#define TOTAL_RECORDS       (2U * RECORDS_PER_BOOT)
#define PAYLOAD_BYTES       4U
#define READ_CAPACITY_BYTES 64U
/* The delay before the first boot writes, which gives its records times above zero. */
#define FIRST_BOOT_DELAY_MS 10U

static struct fkv_flash_port port;
static struct flashkv_zephyr_port port_state;
static struct fkv_series series;
static struct flashkv_zephyr_clock clock;
static struct fkv_time_port time_port;
static uint8_t payload[PAYLOAD_BYTES];
static uint8_t read_data[READ_CAPACITY_BYTES];

/* Fills payload with the bytes of the record number, so that a record read from the wrong place
 * does not match. */
static void fill_payload(uint32_t record_number)
{
    for (size_t index = 0U; index < PAYLOAD_BYTES; ++index) {
        payload[index] = (uint8_t)(record_number + index);
    }
}

static bool read_data_matches_payload(void)
{
    for (size_t index = 0U; index < PAYLOAD_BYTES; ++index) {
        if (read_data[index] != payload[index]) {
            return false;
        }
    }
    return true;
}

/* Opens the flash area of the store and erases each of its sectors. Returns the name of the failed
 * step, or NULL. */
static const char *erase_flash(void)
{
    const struct flash_area *area = NULL;

    if (flash_area_open(PARTITION_ID(flashkv_partition), &area) != 0 ||
        flashkv_zephyr_port_from_area(&port_state, area, &port) != FLASHKV_ZEPHYR_OK) {
        return "flash area";
    }
    for (size_t sector = 0U; sector < port.sector_count; ++sector) {
        if (port.erase(port.context, sector) != FKV_PORT_OK) {
            return "erase";
        }
    }
    return NULL;
}

/* Starts the clock at 0 and opens the series, then starts the clock at the time of the newest
 * record, so that the records written next are not earlier than the ones before. Returns the name
 * of the failed step, or NULL. */
static const char *boot_series(void)
{
    flashkv_zephyr_clock_start(&clock, 0U, &time_port);
    if (fkv_series_open(&series, &port, &time_port) != FKV_OK) {
        return "open";
    }
    flashkv_zephyr_clock_start(&clock, fkv_series_newest_time_ms(&series), &time_port);
    return NULL;
}

static const char *append_records(uint32_t first_record_number)
{
    for (uint32_t offset = 0U; offset < RECORDS_PER_BOOT; ++offset) {
        fill_payload(first_record_number + offset);
        if (fkv_series_append(&series, payload, PAYLOAD_BYTES) != FKV_OK) {
            return "append";
        }
    }
    return NULL;
}

/* Waits, then writes the records of the first boot. */
static const char *write_first_boot(void)
{
    k_msleep(FIRST_BOOT_DELAY_MS);
    return append_records(0U);
}

/* Restarts the clock at 0 and opens the series again, as a reboot does. The newest time that the
 * open finds must be the newest time before the reboot. */
static const char *reboot_series(void)
{
    const uint64_t newest_before_reboot = fkv_series_newest_time_ms(&series);
    const char *failed_step = boot_series();

    if (failed_step != NULL) {
        return failed_step;
    }
    return fkv_series_newest_time_ms(&series) == newest_before_reboot ? NULL
                                                                      : "newest time after reboot";
}

/* Reads every record from the oldest on. Each payload must match its record number, and each time
 * must not be below the time of the record before. */
static const char *check_records(void)
{
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};
    struct fkv_series_entry entry;
    uint64_t previous_time_ms = 0U;

    for (uint32_t record_number = 0U; record_number < TOTAL_RECORDS; ++record_number) {
        fill_payload(record_number);
        if (fkv_series_read_next(&series, &cursor, 0U, &entry, read_data, READ_CAPACITY_BYTES) !=
            FKV_OK) {
            return "read";
        }
        if (entry.data_length != PAYLOAD_BYTES || entry.timestamp_ms < previous_time_ms) {
            return "record order";
        }
        if (!read_data_matches_payload()) {
            return "record data";
        }
        previous_time_ms = entry.timestamp_ms;
    }
    if (fkv_series_read_next(&series, &cursor, 0U, &entry, read_data, READ_CAPACITY_BYTES) !=
        FKV_NOT_FOUND) {
        return "read past the last record";
    }
    return NULL;
}

int main(void)
{
    const char *failed_step = erase_flash();

    if (failed_step == NULL) {
        failed_step = boot_series();
    }
    if (failed_step == NULL) {
        failed_step = write_first_boot();
    }
    if (failed_step == NULL) {
        failed_step = reboot_series();
    }
    if (failed_step == NULL) {
        failed_step = append_records(RECORDS_PER_BOOT);
    }
    if (failed_step == NULL) {
        failed_step = check_records();
    }
    if (failed_step != NULL) {
        printk("time-series-clock: FAIL %s\n", failed_step);
        posix_exit(1);
    }
    printk("time-series-clock: PASS\n");
    posix_exit(0);
    return 0;
}
