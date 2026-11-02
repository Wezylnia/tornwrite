#include "series_time.h"

#include <stddef.h>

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
