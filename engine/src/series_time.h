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

/* Checks that a record appended at time_ms keeps the series in time order. Returns FKV_OUT_OF_ORDER
 * when time_ms is below newest_time_ms, the time of the newest record, and FKV_OK otherwise. Equal
 * times are accepted. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_series_time_check_append(uint64_t newest_time_ms,
                                                                    uint64_t time_ms);

/* Returns the cutoff of the retention filter for a read at now_ms with a period of retention_ms: a
 * record is kept when its timestamp is at least the cutoff. Returns 0, which keeps every record,
 * when retention_ms is 0 and when the period reaches back past time 0. */
uint64_t fkv_series_time_retention_cutoff(uint64_t now_ms, uint64_t retention_ms);

#endif
