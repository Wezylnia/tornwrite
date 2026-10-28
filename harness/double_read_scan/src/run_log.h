#ifndef DOUBLE_READ_SCAN_RUN_LOG_H
#define DOUBLE_READ_SCAN_RUN_LOG_H

#include <stddef.h>
#include <stdint.h>

#include <call_stack/call_stack.h>
#include <double_read/double_read.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <scan/scan.h>

/* One event of a run and the call stack at the moment the checker reports it. */
struct double_read_scan_entry {
    struct double_read_event event;
    size_t frame_count;
    uint64_t offsets[CALL_STACK_MAX_FRAMES];
};

/* The checker of one run, the events it reports, in their order, and the first failure of the
 * checker or of the event buffer. A zeroed log holds no checker and no buffer. */
struct double_read_scan_log {
    struct double_read_checker *checker;
    struct double_read_scan_entry *entries;
    size_t entry_count;
    size_t entry_capacity;
    enum double_read_status status;
};

/* Starts the log of a run whose torn program is the operation `cut_operation_index`: destroys the
 * checker of the previous run, creates one that keeps its events in the log, and empties the
 * events, keeping their buffer. Returns the statuses of double_read_checker_create; on failure the
 * log holds no checker. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_scan_log_start(struct double_read_scan_log *log, uint64_t cut_operation_index);

/* Destroys the checker and frees the event buffer of the log, which is then zeroed. */
void double_read_scan_log_release(struct double_read_scan_log *log);

/* The operation function of a scan watch whose context is a started log: passes the operation to
 * the log's checker and keeps the first failure in the log's status. */
void double_read_scan_log_observe(void *context, const struct fsim_device *device,
                                  uint64_t operation_index, enum fsim_trace_operation operation,
                                  uint64_t address_bytes, uint64_t length_bytes, uint32_t instance);

/* Returns the double-read status of the failure that a scan status names. */
enum double_read_status double_read_scan_status_from_scan(enum scan_status status);

#endif
