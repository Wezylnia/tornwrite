#ifndef FKV_SERIES_TIME_H
#define FKV_SERIES_TIME_H

#include <stdint.h>

#include "flashkv/status.h"
#include "flashkv/time_port.h"

/* Reads the clock of port into time_ms_out. Returns FKV_INVALID_ARGUMENT for a port without a clock
 * function, and the clock's error when the clock fails. time_ms_out is written only when the clock
 * succeeds. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_series_time_now(const struct fkv_time_port *port,
                                                           uint64_t *time_ms_out);

#endif
