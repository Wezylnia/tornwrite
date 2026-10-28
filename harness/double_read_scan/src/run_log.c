#include "run_log.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <call_stack/call_stack.h>
#include <double_read/double_read.h>

/* The number of events that the event buffer holds after its first growth. */
#define DOUBLE_READ_SCAN_FIRST_ENTRY_CAPACITY 8U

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

enum double_read_status double_read_scan_log_start(struct double_read_scan_log *log,
                                                   uint64_t cut_operation_index)
{
    double_read_checker_destroy(log->checker);
    log->checker = NULL;
    log->entry_count = 0U;
    log->status = DOUBLE_READ_STATUS_OK;
    return double_read_checker_create(cut_operation_index, keep_event, log, &log->checker);
}

void double_read_scan_log_release(struct double_read_scan_log *log)
{
    double_read_checker_destroy(log->checker);
    free(log->entries);
    *log = (struct double_read_scan_log){NULL, NULL, 0U, 0U, DOUBLE_READ_STATUS_OK};
}

void double_read_scan_log_observe(void *context, const struct fsim_device *device,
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

enum double_read_status double_read_scan_status_from_scan(enum scan_status status)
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
