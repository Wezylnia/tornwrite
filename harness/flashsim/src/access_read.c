#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

static enum fsim_status fsim_validate_read(const struct fsim_device *device, size_t address_bytes,
                                           const uint8_t *buffer, size_t length_bytes)
{
    if (length_bytes != 0U && buffer == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    if (address_bytes > device->size_bytes || length_bytes > device->size_bytes - address_bytes) {
        return FSIM_STATUS_OUT_OF_RANGE;
    }

    if (address_bytes % device->geometry.read_unit_bytes != 0U ||
        length_bytes % device->geometry.read_unit_bytes != 0U) {
        return FSIM_STATUS_ALIGNMENT;
    }
    return FSIM_STATUS_OK;
}

static bool fsim_range_has_unstable_bits(const struct fsim_device *device, size_t address_bytes,
                                         size_t length_bytes)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        if (device->unstable_masks[address_bytes + index] != 0U) {
            return true;
        }
    }
    return false;
}

static enum fsim_status fsim_select_unstable_read_bit(uint8_t *observed_byte, uint8_t bit_mask,
                                                      struct choice_driver *choices)
{
    uint32_t selected_value = 0U;
    const enum fsim_status status =
        fsim_pick_value(choices, FSIM_UNSTABLE_READ_VALUE_COUNT, &selected_value);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    if (selected_value == 0U) {
        *observed_byte &= (uint8_t)~bit_mask;
    } else {
        *observed_byte |= bit_mask;
    }
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_materialize_unstable_byte(uint8_t stored_byte, uint8_t unstable_mask,
                                                       struct choice_driver *choices,
                                                       uint8_t *observed_byte_out)
{
    uint8_t observed_byte = stored_byte;
    for (uint32_t bit_index = 0U; bit_index < FSIM_BITS_PER_BYTE; ++bit_index) {
        const uint8_t bit_mask = (uint8_t)(1U << bit_index);
        if ((unstable_mask & bit_mask) == 0U) {
            continue;
        }
        const enum fsim_status status =
            fsim_select_unstable_read_bit(&observed_byte, bit_mask, choices);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    *observed_byte_out = observed_byte;
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_materialize_read(const struct fsim_device *device,
                                              size_t address_bytes, uint8_t *buffer,
                                              size_t length_bytes, struct choice_driver *choices)
{
    if (!fsim_range_has_unstable_bits(device, address_bytes, length_bytes)) {
        memcpy(buffer, &device->storage[address_bytes], length_bytes);
        return FSIM_STATUS_OK;
    }

    uint8_t *planned_bytes = malloc(length_bytes);
    if (planned_bytes == NULL) {
        return FSIM_STATUS_NO_MEMORY;
    }
    for (size_t index = 0U; index < length_bytes; ++index) {
        const enum fsim_status status = fsim_materialize_unstable_byte(
            device->storage[address_bytes + index], device->unstable_masks[address_bytes + index],
            choices, &planned_bytes[index]);
        if (status != FSIM_STATUS_OK) {
            free(planned_bytes);
            return status;
        }
    }
    memcpy(buffer, planned_bytes, length_bytes);
    free(planned_bytes);
    return FSIM_STATUS_OK;
}

static FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_read_with_driver(struct fsim_device *device, size_t address_bytes, uint8_t *buffer,
                      size_t length_bytes, struct choice_driver *choices)
{
    if (device == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->interrupted) {
        return FSIM_STATUS_DEVICE_INTERRUPTED;
    }
    const enum fsim_status validation_status =
        fsim_validate_read(device, address_bytes, buffer, length_bytes);
    if (validation_status != FSIM_STATUS_OK || length_bytes == 0U) {
        return validation_status;
    }

    uint64_t next_time_ns = 0U;
    const enum fsim_status operation_status = fsim_prepare_operation(
        device, device->timing.read_ns_per_byte, length_bytes, &next_time_ns);
    if (operation_status != FSIM_STATUS_OK) {
        return operation_status;
    }
    if (fsim_torn_operation_is_due(device)) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    const bool clean_cut_is_due = fsim_clean_cut_is_due(device);
    if (clean_cut_is_due && device->clean_cut_phase == FSIM_CUT_PHASE_BEFORE) {
        device->interrupted = true;
        return FSIM_STATUS_POWER_CUT;
    }
    const enum fsim_status read_status =
        device->resolve_at_first_access
            ? fsim_materialize_resolving_read(device, address_bytes, buffer, length_bytes, choices)
            : fsim_materialize_read(device, address_bytes, buffer, length_bytes, choices);
    if (read_status != FSIM_STATUS_OK) {
        return read_status;
    }
    const enum fsim_status finish_status =
        fsim_finish_operation(device, next_time_ns, clean_cut_is_due);
    fsim_notify_operation(device, FSIM_TRACE_OPERATION_READ, address_bytes, length_bytes,
                          finish_status);
    return finish_status;
}

enum fsim_status fsim_read(struct fsim_device *device, size_t address_bytes, uint8_t *buffer,
                           size_t length_bytes)
{
    return fsim_read_with_driver(device, address_bytes, buffer, length_bytes,
                                 device == NULL ? NULL : device->choices);
}
