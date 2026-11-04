#include <flashkv/status.h>
#include <flashkv_zephyr/zephyr_clock.h>
#include <zephyr/kernel.h>

/* The time of the clock: its base plus the uptime that elapsed since its start. */
static enum fkv_status uptime_now_ms(void *context, uint64_t *time_ms_out)
{
    const struct flashkv_zephyr_clock *clock = context;

    *time_ms_out = clock->base_ms + (uint64_t)(k_uptime_get() - clock->start_uptime_ms);
    return FKV_OK;
}

void flashkv_zephyr_clock_start(struct flashkv_zephyr_clock *clock, uint64_t base_ms,
                                struct fkv_time_port *time_out)
{
    clock->start_uptime_ms = k_uptime_get();
    clock->base_ms = base_ms;
    time_out->context = clock;
    time_out->now_ms = uptime_now_ms;
}
