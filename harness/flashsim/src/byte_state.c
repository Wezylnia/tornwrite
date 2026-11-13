#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

enum fsim_status fsim_device_get_byte_state(const struct fsim_device *device, size_t address_bytes,
                                            struct fsim_byte_state *state_out)
{
    if (device == NULL || state_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (address_bytes >= device->size_bytes) {
        return FSIM_STATUS_OUT_OF_RANGE;
    }
    state_out->stored_value = device->storage[address_bytes];
    state_out->unstable_mask = device->unstable_masks[address_bytes];
    state_out->deferred_mask = device->deferred_masks[address_bytes];
    state_out->last_read = (enum fsim_last_read)device->last_read_values[address_bytes];
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_get_erase_base(const struct fsim_device *device, size_t address_bytes,
                                            enum fsim_erase_base *base_out)
{
    if (device == NULL || base_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (address_bytes >= device->size_bytes) {
        return FSIM_STATUS_OUT_OF_RANGE;
    }
    *base_out = (enum fsim_erase_base)device->erase_bases[address_bytes];
    return FSIM_STATUS_OK;
}
