#ifndef FLASHSIM_TRACE_H
#define FLASHSIM_TRACE_H

#include <stdio.h>

#include <flashsim/flashsim.h>

enum fsim_trace_operation {
    FSIM_TRACE_OPERATION_INVALID = -1,
    FSIM_TRACE_OPERATION_READ = 0,
    FSIM_TRACE_OPERATION_PROGRAM = 1,
    FSIM_TRACE_OPERATION_ERASE = 2
};

/* Writes one flash_operation record, followed by LF, to `stream`. The operation index is
 * one-based, the operation is read, program or erase, and `result` is zero or a negative module
 * error. The caller owns and flushes `stream`. Invalid arguments write no bytes. Returns
 * INVALID_ARGUMENT, COUNTER_OVERFLOW, NO_MEMORY, or IO_ERROR on failure. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_trace_write_flash_operation(FILE *stream, uint64_t operation_index,
                                 enum fsim_trace_operation operation, uint64_t address_bytes,
                                 uint64_t length_bytes, int32_t result);

#endif
