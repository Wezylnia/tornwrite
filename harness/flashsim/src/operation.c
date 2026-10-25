#include <stdint.h>
#include <stdlib.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

static FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_compute_next_time(uint64_t current_time_ns, uint64_t nanoseconds_per_unit, size_t unit_count,
                       uint64_t *next_time_ns_out)
{
    const uint64_t unit_count_u64 = (uint64_t)unit_count;
    if ((size_t)unit_count_u64 != unit_count) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }

    if (unit_count_u64 != 0U && nanoseconds_per_unit > UINT64_MAX / unit_count_u64) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }

    const uint64_t operation_time_ns = nanoseconds_per_unit * unit_count_u64;
    if (operation_time_ns > UINT64_MAX - current_time_ns) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }

    *next_time_ns_out = current_time_ns + operation_time_ns;
    return FSIM_STATUS_OK;
}

FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_prepare_operation(const struct fsim_device *device,
                                                                uint64_t nanoseconds_per_unit,
                                                                size_t unit_count,
                                                                uint64_t *next_time_ns_out)
{
    if (device->stats.operation_count == UINT64_MAX) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }

    return fsim_compute_next_time(device->stats.simulated_time_ns, nanoseconds_per_unit, unit_count,
                                  next_time_ns_out);
}

void fsim_complete_operation(struct fsim_device *device, uint64_t next_time_ns)
{
    ++device->stats.operation_count;
    device->stats.simulated_time_ns = next_time_ns;
}

void fsim_notify_operation(struct fsim_device *device, enum fsim_trace_operation operation,
                           uint64_t address_bytes, uint64_t length_bytes, enum fsim_status status)
{
    device->last_operation_status = status;
    if (device->operation_observer != NULL) {
        device->operation_observer(device->operation_observer_context,
                                   device->stats.operation_count, operation, address_bytes,
                                   length_bytes);
    }
}

bool fsim_torn_operation_is_due(const struct fsim_device *device)
{
    return device->torn_kind != FSIM_TORN_NONE &&
           device->stats.operation_count + 1U == device->torn_operation_index;
}

enum fsim_status fsim_pick_value(struct choice_driver *choices, uint32_t upper_bound,
                                 uint32_t *value_out)
{
    const enum choice_status status = choice_pick(choices, upper_bound, value_out);
    if (status == CHOICE_STATUS_OK) {
        return FSIM_STATUS_OK;
    }
    if (status == CHOICE_STATUS_NO_MEMORY) {
        return FSIM_STATUS_NO_MEMORY;
    }
    if (status == CHOICE_STATUS_COUNTER_OVERFLOW) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }
    return FSIM_STATUS_CHOICE_ERROR;
}

bool fsim_clean_cut_is_due(const struct fsim_device *device)
{
    return device->clean_cut_armed &&
           device->stats.operation_count + 1U == device->clean_cut_operation_index;
}

FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_finish_operation(struct fsim_device *device, uint64_t next_time_ns, bool clean_cut_is_due)
{
    fsim_complete_operation(device, next_time_ns);
    if (clean_cut_is_due && device->clean_cut_phase == FSIM_CUT_PHASE_AFTER) {
        device->interrupted = true;
        return FSIM_STATUS_POWER_CUT;
    }
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_finish_torn_operation(struct fsim_device *device, uint64_t next_time_ns)
{
    fsim_complete_operation(device, next_time_ns);
    device->interrupted = true;
    fsim_clear_torn_fault(device);
    return FSIM_STATUS_POWER_CUT;
}
