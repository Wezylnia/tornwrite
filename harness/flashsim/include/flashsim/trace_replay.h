#ifndef FLASHSIM_TRACE_REPLAY_H
#define FLASHSIM_TRACE_REPLAY_H

#include <stdint.h>
#include <stdio.h>

#include <flashsim/flashsim.h>

/* The longest line of a trace, in bytes, line end excluded. */
#define FSIM_TRACE_LINE_MAX_BYTES 511U

/* The counts of one replay. A record counts in `operation_count` and in the count of its kind when
 * its result is 0 and the device accepts it, and in `nonzero_result_count` when its result is not
 * 0. */
struct fsim_trace_replay_summary {
    /* Records read, a record that fails included. */
    uint64_t record_count;
    uint64_t operation_count;
    uint64_t read_count;
    uint64_t program_count;
    uint64_t erase_count;
    uint64_t nonzero_result_count;
};

/* Reads flash_operation records from `stream`, one per line up to the end of the stream, and
 * applies them in order to `device`, which should have run no operation and have the timing to
 * measure. A record whose result is 0 is applied: a read reads its range, a program writes zero
 * bytes over its range, and an erase erases its sector, because a record holds no payload bytes. A
 * record whose result is not 0 is counted in `nonzero_result_count` and not applied, because its
 * partial effect is not in the record. The device's statistics, erase counters and stored bytes
 * then describe the replay.
 *
 * `summary_out` is cleared on entry and holds the counts of the records handled when the call
 * returns. The replay stops at the first record that fails and leaves the device as it was before
 * that record.
 *
 * Returns INVALID_ARGUMENT for a NULL argument; INVALID_TRACE for a line that is not a
 * flash_operation record of schema version 1 with its fields in the order of docs/record-schema.md
 * (white space may stand between tokens), a line that holds a NUL byte or is longer than
 * FSIM_TRACE_LINE_MAX_BYTES, an operation index of 0, a length of 0, a positive result, and an
 * erase whose address is not the start of a sector or whose length is not the sector size;
 * IO_ERROR when `stream` cannot be read; NO_MEMORY when the byte buffers of the replay cannot be
 * allocated; or the status of the first applied operation that the device refuses: OUT_OF_RANGE,
 * ALIGNMENT, COUNTER_OVERFLOW or DEVICE_INTERRUPTED. The caller owns `device` and `stream`. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_trace_replay(struct fsim_device *device, FILE *stream,
                  struct fsim_trace_replay_summary *summary_out);

/* Writes one trace_replay_result record, followed by LF, to `stream`: the counts of `summary`, the
 * simulated time of `device` and the erase count of each of its sectors, in sector order. The
 * caller owns and flushes `stream`. Invalid arguments write no bytes. Returns INVALID_ARGUMENT for
 * a NULL argument; COUNTER_OVERFLOW or NO_MEMORY when the record cannot be built; or IO_ERROR when
 * the stream rejects the bytes. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_trace_write_replay_result(FILE *stream, const struct fsim_device *device,
                               const struct fsim_trace_replay_summary *summary);

#endif
