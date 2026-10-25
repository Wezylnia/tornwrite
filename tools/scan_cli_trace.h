#ifndef TOOLS_SCAN_CLI_TRACE_H
#define TOOLS_SCAN_CLI_TRACE_H

#include <stdio.h>

#include <scan/target.h>

#if defined(__GNUC__) || defined(__clang__)
#define SCAN_CLI_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define SCAN_CLI_WARN_UNUSED_RESULT
#endif

enum scan_cli_trace_status {
    SCAN_CLI_TRACE_STATUS_OK = 0,
    SCAN_CLI_TRACE_STATUS_INVALID_ARGUMENT = -1,
    SCAN_CLI_TRACE_STATUS_NO_MEMORY = -2,
    SCAN_CLI_TRACE_STATUS_BUSY = -3,
    SCAN_CLI_TRACE_STATUS_IO_ERROR = -4
};

/* The recorder of the flash operations that a scan target's device performs. */
struct scan_cli_trace;

/* Creates a recorder for `target` and binds it. The target that scan_cli_trace_target returns
 * forwards every call to `target` and attaches the recorder's observer to each flash device that
 * its create function is given. The recorder keeps the operations of the last device that had run
 * no operation when create was given it, so the trace of a replayed case is the case's own device
 * and not the devices that measured the update before it.
 *
 * The scan target interface passes no context to its functions, so the traced target reaches its
 * recorder through one static binding: at most one recorder is bound at a time, and a second
 * scan_cli_trace_begin returns BUSY until scan_cli_trace_end releases the first. The program is
 * single-threaded.
 *
 * Returns INVALID_ARGUMENT for a NULL argument, BUSY when a recorder is bound, and NO_MEMORY. On
 * failure `*trace_out` is NULL. The caller owns the recorder and releases it with
 * scan_cli_trace_end, which must outlive every use of the traced target. */
SCAN_CLI_WARN_UNUSED_RESULT enum scan_cli_trace_status
scan_cli_trace_begin(const struct scan_target *target, struct scan_cli_trace **trace_out);

/* Returns the traced target of `trace`, which stays valid until scan_cli_trace_end. It has the name
 * of the wrapped target. Returns NULL for a NULL recorder. */
const struct scan_target *scan_cli_trace_target(const struct scan_cli_trace *trace);

/* Writes the recorded operations to `stream` as flash_operation records, in order, each followed by
 * LF. Each operation is written with the status that the device returned for it: the result -10,
 * the power-cut status, for an operation that a power cut interrupted, the result -14, the
 * operation-failed status, for an operation that a worn sector failed, and 0 for every other
 * operation. The caller owns and flushes `stream`.
 * Returns INVALID_ARGUMENT for a NULL argument, NO_MEMORY when the recorder could not keep an
 * operation (the trace is then incomplete and nothing is written), and IO_ERROR when the stream
 * rejects a record. */
SCAN_CLI_WARN_UNUSED_RESULT enum scan_cli_trace_status
scan_cli_trace_write(const struct scan_cli_trace *trace, FILE *stream);

/* Unbinds `trace` and releases it. Accepts NULL. */
void scan_cli_trace_end(struct scan_cli_trace *trace);

#endif
