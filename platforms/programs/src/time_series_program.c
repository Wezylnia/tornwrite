#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <time_series_program.h>

/* Fills the payload with the bytes of the record number, so that a record read from the wrong place
 * does not match. */
static void fill_payload(struct time_series_program *program, uint32_t record_number)
{
    for (size_t index = 0U; index < TIME_SERIES_PAYLOAD_BYTES; ++index) {
        program->payload[index] = (uint8_t)(record_number + index);
    }
}

static bool read_data_matches_payload(const struct time_series_program *program)
{
    for (size_t index = 0U; index < TIME_SERIES_PAYLOAD_BYTES; ++index) {
        if (program->read_data[index] != program->payload[index]) {
            return false;
        }
    }
    return true;
}

/* Erases every sector of the flash. Returns the name of the failed step, or NULL. */
static const char *erase_flash(const struct fkv_flash_port *port)
{
    for (size_t sector = 0U; sector < port->sector_count; ++sector) {
        if (port->erase(port->context, sector) != FKV_PORT_OK) {
            return "erase";
        }
    }
    return NULL;
}

/* Starts the clock at 0 and opens the series, then starts the clock at the time of the newest
 * record, so that the records written next are not earlier than the ones before. Returns the name
 * of the failed step, or NULL. */
static const char *boot_series(struct time_series_program *program)
{
    const struct time_series_hooks *hooks = program->hooks;

    hooks->start_clock(hooks->clock_context, 0U, &program->time_port);
    if (fkv_series_open(&program->series, program->port, &program->time_port) != FKV_OK) {
        return "open";
    }
    hooks->start_clock(hooks->clock_context, fkv_series_newest_time_ms(&program->series),
                       &program->time_port);
    return NULL;
}

/* Reads the clock into the record time of record_number, when the clock's reads are exact. Returns
 * the name of the failed step, or NULL. */
static const char *read_record_time(struct time_series_program *program, uint32_t record_number)
{
    if (!program->hooks->exact_record_times) {
        return NULL;
    }
    if (program->time_port.now_ms(program->time_port.context,
                                  &program->record_time_ms[record_number]) != FKV_OK) {
        return "clock read";
    }
    return NULL;
}

static const char *append_records(struct time_series_program *program, uint32_t first_record_number)
{
    for (uint32_t offset = 0U; offset < TIME_SERIES_RECORDS_PER_BOOT; ++offset) {
        const uint32_t record_number = first_record_number + offset;
        const char *failed_step = NULL;

        fill_payload(program, record_number);
        failed_step = read_record_time(program, record_number);
        if (failed_step != NULL) {
            return failed_step;
        }
        if (fkv_series_append(&program->series, program->payload, TIME_SERIES_PAYLOAD_BYTES) !=
            FKV_OK) {
            return "append";
        }
    }
    return NULL;
}

/* Waits, then writes the records of the first boot. */
static const char *write_first_boot(struct time_series_program *program)
{
    program->hooks->wait_ms(program->hooks->clock_context, TIME_SERIES_FIRST_BOOT_DELAY_MS);
    return append_records(program, 0U);
}

/* Restarts the clock and opens the series again, as a reboot does. The newest time that the open
 * finds must be the newest time before the reboot. */
static const char *reboot_series(struct time_series_program *program)
{
    const uint64_t newest_before_reboot = fkv_series_newest_time_ms(&program->series);
    const char *failed_step = boot_series(program);

    if (failed_step != NULL) {
        return failed_step;
    }
    return fkv_series_newest_time_ms(&program->series) == newest_before_reboot
               ? NULL
               : "newest time after reboot";
}

/* Reads every record from the oldest on. Each payload must match its record number, and each time
 * must not be below the time of the record before. The first record is written after the delay of
 * the first boot, so its time is at least that delay: this is a bound, because a clock that moves
 * on its own may read later. With exact record times, each time is the one read before its
 * append. */
static const char *check_records(struct time_series_program *program)
{
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};
    struct fkv_series_entry entry;
    uint64_t previous_time_ms = 0U;

    for (uint32_t record_number = 0U; record_number < TIME_SERIES_TOTAL_RECORDS; ++record_number) {
        fill_payload(program, record_number);
        if (fkv_series_read_next(&program->series, &cursor, 0U, &entry, program->read_data,
                                 TIME_SERIES_READ_CAPACITY_BYTES) != FKV_OK) {
            return "read";
        }
        if (entry.data_length != TIME_SERIES_PAYLOAD_BYTES ||
            entry.timestamp_ms < previous_time_ms) {
            return "record order";
        }
        if (record_number == 0U && entry.timestamp_ms < TIME_SERIES_FIRST_BOOT_DELAY_MS) {
            return "first record time";
        }
        if (program->hooks->exact_record_times &&
            entry.timestamp_ms != program->record_time_ms[record_number]) {
            return "record time";
        }
        if (!read_data_matches_payload(program)) {
            return "record data";
        }
        previous_time_ms = entry.timestamp_ms;
    }
    if (fkv_series_read_next(&program->series, &cursor, 0U, &entry, program->read_data,
                             TIME_SERIES_READ_CAPACITY_BYTES) != FKV_NOT_FOUND) {
        return "read past the last record";
    }
    return NULL;
}

const char *time_series_run(struct time_series_program *program, const struct fkv_flash_port *port,
                            const struct time_series_hooks *hooks)
{
    const char *failed_step = NULL;

    program->port = port;
    program->hooks = hooks;
    failed_step = erase_flash(port);
    if (failed_step == NULL) {
        failed_step = boot_series(program);
    }
    if (failed_step == NULL) {
        failed_step = write_first_boot(program);
    }
    if (failed_step == NULL) {
        failed_step = reboot_series(program);
    }
    if (failed_step == NULL) {
        failed_step = append_records(program, TIME_SERIES_RECORDS_PER_BOOT);
    }
    if (failed_step == NULL) {
        failed_step = check_records(program);
    }
    return failed_step;
}
