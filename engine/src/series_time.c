#include "series_time.h"

#include <stddef.h>

#include "flashkv/series.h"

enum fkv_status fkv_series_time_now(const struct fkv_time_port *port, uint64_t *time_ms_out)
{
    uint64_t now = 0U;
    enum fkv_status status = FKV_OK;

    if (port->now_ms == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    status = port->now_ms(port->context, &now);
    if (status != FKV_OK) {
        return status;
    }
    *time_ms_out = now;
    return FKV_OK;
}

enum fkv_status fkv_series_time_check_append(uint64_t newest_time_ms, uint64_t time_ms)
{
    return time_ms < newest_time_ms ? FKV_OUT_OF_ORDER : FKV_OK;
}

uint64_t fkv_series_time_retention_cutoff(uint64_t now_ms, uint64_t retention_ms)
{
    if (retention_ms == 0U || retention_ms >= now_ms) {
        return 0U;
    }
    return now_ms - retention_ms;
}
