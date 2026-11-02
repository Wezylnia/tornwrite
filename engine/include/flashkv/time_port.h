#ifndef FLASHKV_TIME_PORT_H
#define FLASHKV_TIME_PORT_H

#include <stdint.h>

#include "flashkv/status.h"

/* Reads the current time in milliseconds into time_ms_out and returns FKV_OK. When the clock fails
 * it returns an error and leaves time_ms_out unchanged. The context of the port is passed
 * unchanged. */
typedef enum fkv_status (*fkv_time_now_fn)(void *context, uint64_t *time_ms_out);

/* The clock of a time-series store. A port without a clock function is refused by the store. */
struct fkv_time_port {
    void *context;
    fkv_time_now_fn now_ms;
};

#endif
