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

/* Receives each flash operation when it completes. `operation_index` is the one-based index of the
 * completed operation. An erase reports the first byte and the size of its sector. The status that
 * the operation returned is the one that fsim_device_get_last_operation_status reports during the
 * call. */
typedef void (*fsim_operation_observer)(void *context, uint64_t operation_index,
                                        enum fsim_trace_operation operation, uint64_t address_bytes,
                                        uint64_t length_bytes);

/* Attaches `observer` to `device`, or detaches it when `observer` is NULL. `context` is passed back
 * to every call unchanged. Returns INVALID_ARGUMENT when `device` is NULL. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_set_operation_observer(struct fsim_device *device, fsim_operation_observer observer,
                                   void *context);

/* Returns the observer and the context that `device` holds, as fsim_device_set_operation_observer
 * set them: both NULL when none is attached. Returns INVALID_ARGUMENT when `device`, `observer_out`
 * or `context_out` is NULL. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_get_operation_observer(const struct fsim_device *device,
                                   fsim_operation_observer *observer_out, void **context_out);

/* Writes one flash_operation record, followed by LF, to `stream`. The operation index is
 * one-based, the operation is read, program or erase, and `result` is zero or a negative module
 * error. The caller owns and flushes `stream`. Invalid arguments write no bytes. Returns
 * INVALID_ARGUMENT, COUNTER_OVERFLOW, NO_MEMORY, or IO_ERROR on failure. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_trace_write_flash_operation(FILE *stream, uint64_t operation_index,
                                 enum fsim_trace_operation operation, uint64_t address_bytes,
                                 uint64_t length_bytes, int32_t result);

#endif
