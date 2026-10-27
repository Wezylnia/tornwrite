#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <call_stack/call_stack.h>
#include <choice/choice.h>
#include <double_read/record.h>
#include <double_read_scan/double_read_scan.h>

/* The number of events that the event buffer holds after its first growth. */
#define DOUBLE_READ_SCAN_FIRST_ENTRY_CAPACITY 8U

/* One event of the run and the call stack at the moment the checker reports it. */
struct double_read_scan_entry {
    struct double_read_event event;
    size_t frame_count;
    uint64_t offsets[CALL_STACK_MAX_FRAMES];
};

/* The checker of a run, the events it reports, in their order, and the first failure of the
 * checker or of the event buffer. */
struct double_read_scan_log {
    struct double_read_checker *checker;
    struct double_read_scan_entry *entries;
    size_t entry_count;
    size_t entry_capacity;
    enum double_read_status status;
};

/* Makes room for one more entry. Returns false when the buffer cannot grow. */
static bool reserve_entry(struct double_read_scan_log *log)
{
    if (log->entry_count < log->entry_capacity) {
        return true;
    }
    size_t capacity = DOUBLE_READ_SCAN_FIRST_ENTRY_CAPACITY;
    if (log->entry_capacity != 0U) {
        if (log->entry_capacity > SIZE_MAX / 2U / sizeof(*log->entries)) {
            return false;
        }
        capacity = log->entry_capacity * 2U;
    }
    struct double_read_scan_entry *entries = realloc(log->entries, capacity * sizeof(*entries));
    if (entries == NULL) {
        return false;
    }
    log->entries = entries;
    log->entry_capacity = capacity;
    return true;
}

/* Keeps an event that the checker reports, with the call stack that leads to it. */
static void keep_event(void *context, const struct double_read_event *event)
{
    struct double_read_scan_log *log = context;

    if (log->status != DOUBLE_READ_STATUS_OK) {
        return;
    }
    if (!reserve_entry(log)) {
        log->status = DOUBLE_READ_STATUS_NO_MEMORY;
        return;
    }
    struct double_read_scan_entry *entry = &log->entries[log->entry_count];
    entry->event = *event;
    if (call_stack_capture(0U, entry->offsets, CALL_STACK_MAX_FRAMES, &entry->frame_count) !=
        CALL_STACK_STATUS_OK) {
        log->status = DOUBLE_READ_STATUS_INVALID_ARGUMENT;
        return;
    }
    ++log->entry_count;
}

/* Passes one operation of the run to the checker and keeps its first failure. */
static void observe_operation(void *context, const struct fsim_device *device,
                              uint64_t operation_index, enum fsim_trace_operation operation,
                              uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    struct double_read_scan_log *log = context;

    if (log->status != DOUBLE_READ_STATUS_OK) {
        return;
    }
    const enum double_read_status status = double_read_checker_observe(
        log->checker, device, operation_index, operation, address_bytes, length_bytes, instance);
    if (status != DOUBLE_READ_STATUS_OK) {
        log->status = status;
    }
}

/* Maps a scan status to the double-read status of the same failure. */
static enum double_read_status status_from_scan(enum scan_status status)
{
    switch (status) {
    case SCAN_STATUS_OK:
        return DOUBLE_READ_STATUS_OK;
    case SCAN_STATUS_INVALID_ARGUMENT:
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    case SCAN_STATUS_NO_MEMORY:
        return DOUBLE_READ_STATUS_NO_MEMORY;
    case SCAN_STATUS_DEVICE_ERROR:
        return DOUBLE_READ_STATUS_DEVICE_ERROR;
    case SCAN_STATUS_COUNTER_OVERFLOW:
        return DOUBLE_READ_STATUS_COUNTER_OVERFLOW;
    case SCAN_STATUS_IO_ERROR:
    default:
        return DOUBLE_READ_STATUS_IO_ERROR;
    }
}

/* Runs the deferred case of `run` with the checker of `log` on each of its operations. */
static enum double_read_status
run_watched(const struct scan_target *target, const struct scan_config *config,
            const struct double_read_run *run, struct choice_driver *driver,
            struct double_read_scan_log *log, struct scan_deferred_result *result_out)
{
    struct scan_preload_plan plan = {false, 0U};
    enum scan_status status = scan_plan_preload(target, config, &plan);
    if (status == SCAN_STATUS_OK) {
        const struct scan_operation_watch watch = {observe_operation, log};
        status = scan_run_deferred_case_watched(target, config, &plan, run->cut_operation_index,
                                                run->max_value_changes, driver, NULL, &watch,
                                                result_out);
    }
    if (status != SCAN_STATUS_OK) {
        return status_from_scan(status);
    }
    return log->status;
}

/* Writes the record of each kept event of `log` and counts the events by kind. */
static enum double_read_status write_events(FILE *stream, const struct double_read_run *run,
                                            const struct double_read_scan_log *log,
                                            struct double_read_scan_counts *counts_out)
{
    for (size_t index = 0U; index < log->entry_count; ++index) {
        const struct double_read_scan_entry *entry = &log->entries[index];
        const struct double_read_call_stack stack = {entry->offsets, entry->frame_count};
        const enum double_read_status status =
            double_read_write_event(stream, run, &entry->event, &stack);
        if (status != DOUBLE_READ_STATUS_OK) {
            return status;
        }
        ++counts_out->events[(size_t)entry->event.kind];
    }
    return DOUBLE_READ_STATUS_OK;
}

/* Runs the case with a replay driver of the choices, then writes the records of its events with the
 * choices that the run took. */
static enum double_read_status
run_and_write(const struct scan_target *target, const struct scan_config *config,
              struct double_read_run *run, FILE *stream, struct double_read_scan_log *log,
              struct double_read_scan_counts *counts_out, struct scan_deferred_result *result_out)
{
    struct choice_driver *driver = NULL;
    if (choice_create_replay(run->choices, run->choice_count, &driver) != CHOICE_STATUS_OK) {
        return DOUBLE_READ_STATUS_NO_MEMORY;
    }
    enum double_read_status status = run_watched(target, config, run, driver, log, result_out);
    if (status == DOUBLE_READ_STATUS_OK &&
        choice_get_recorded(driver, &run->choices, &run->choice_count) != CHOICE_STATUS_OK) {
        status = DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    if (status == DOUBLE_READ_STATUS_OK) {
        status = write_events(stream, run, log, counts_out);
    }
    choice_driver_destroy(driver);
    return status;
}

enum double_read_status double_read_scan_run(const struct scan_target *target,
                                             const struct scan_config *config,
                                             uint64_t cut_operation_index,
                                             uint32_t max_value_changes, const uint32_t *choices,
                                             size_t choice_count, FILE *stream,
                                             struct double_read_scan_counts *counts_out,
                                             struct scan_deferred_result *result_out)
{
    if (counts_out != NULL) {
        *counts_out = (struct double_read_scan_counts){{0U}};
    }
    if (result_out != NULL) {
        *result_out = (struct scan_deferred_result){0};
    }
    if (target == NULL || config == NULL || stream == NULL || counts_out == NULL ||
        result_out == NULL || (choices == NULL && choice_count > 0U)) {
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    struct double_read_run run = {target->name,
                                  config->workload_seed,
                                  cut_operation_index,
                                  max_value_changes,
                                  config->retry_interrupted_update,
                                  config->preload_before_update,
                                  config->choose_completed_units,
                                  choices,
                                  choice_count};
    struct double_read_scan_log log = {NULL, NULL, 0U, 0U, DOUBLE_READ_STATUS_OK};
    enum double_read_status status =
        double_read_checker_create(cut_operation_index, keep_event, &log, &log.checker);
    if (status == DOUBLE_READ_STATUS_OK) {
        status = run_and_write(target, config, &run, stream, &log, counts_out, result_out);
    }
    if (status != DOUBLE_READ_STATUS_OK) {
        *counts_out = (struct double_read_scan_counts){{0U}};
        *result_out = (struct scan_deferred_result){0};
    }
    double_read_checker_destroy(log.checker);
    free(log.entries);
    return status;
}
