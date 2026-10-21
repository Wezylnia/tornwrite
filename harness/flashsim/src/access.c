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
        device->resolve_at_first_read
            ? fsim_materialize_resolving_read(device, address_bytes, buffer, length_bytes, choices)
            : fsim_materialize_read(device, address_bytes, buffer, length_bytes, choices);
    if (read_status != FSIM_STATUS_OK) {
        return read_status;
    }
    const enum fsim_status finish_status =
        fsim_finish_operation(device, next_time_ns, clean_cut_is_due);
    fsim_notify_operation(device, FSIM_TRACE_OPERATION_READ, address_bytes, length_bytes);
    return finish_status;
}

enum fsim_status fsim_read(struct fsim_device *device, size_t address_bytes, uint8_t *buffer,
                           size_t length_bytes)
{
    return fsim_read_with_driver(device, address_bytes, buffer, length_bytes,
                                 device == NULL ? NULL : device->choices);
}

static enum fsim_status fsim_validate_program(const struct fsim_device *device,
                                              size_t address_bytes, const uint8_t *buffer,
                                              size_t length_bytes)
{
    if (length_bytes != 0U && buffer == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    if (address_bytes > device->size_bytes || length_bytes > device->size_bytes - address_bytes) {
        return FSIM_STATUS_OUT_OF_RANGE;
    }

    if (address_bytes % device->geometry.program_unit_bytes != 0U ||
        length_bytes % device->geometry.program_unit_bytes != 0U) {
        return FSIM_STATUS_ALIGNMENT;
    }
    return FSIM_STATUS_OK;
}

static bool fsim_range_touches_weak_sector(const struct fsim_device *device, size_t address_bytes,
                                           size_t length_bytes)
{
    const size_t first_sector = address_bytes / device->geometry.sector_size_bytes;
    const size_t last_sector =
        (address_bytes + length_bytes - 1U) / device->geometry.sector_size_bytes;
    for (size_t sector = first_sector; sector <= last_sector; ++sector) {
        if (device->weak_sectors[sector] != 0U) {
            return true;
        }
    }
    return false;
}

static enum fsim_status fsim_select_weak_program_bit(uint8_t old_byte, uint8_t desired_byte,
                                                     uint8_t bit_mask, uint8_t *unstable_mask,
                                                     struct choice_driver *choices,
                                                     uint8_t *stored_byte)
{
    if ((old_byte & (uint8_t)~desired_byte & bit_mask) == 0U) {
        return FSIM_STATUS_OK;
    }

    uint32_t selected_state = 0U;
    const enum fsim_status status =
        fsim_pick_value(choices, FSIM_PROGRAM_BIT_STATE_COUNT, &selected_state);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    if (selected_state != FSIM_PROGRAM_BIT_PROGRAMMED) {
        *stored_byte |= bit_mask;
    }
    if (selected_state == FSIM_PROGRAM_BIT_UNSTABLE) {
        *unstable_mask |= bit_mask;
    }
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_select_weak_program_byte(uint8_t old_byte, uint8_t desired_byte,
                                                      uint8_t *unstable_mask,
                                                      struct choice_driver *choices,
                                                      uint8_t *stored_byte_out)
{
    uint8_t stored_byte = desired_byte;
    for (uint32_t bit_index = 0U; bit_index < FSIM_BITS_PER_BYTE; ++bit_index) {
        const uint8_t bit_mask = (uint8_t)(1U << bit_index);
        const enum fsim_status status = fsim_select_weak_program_bit(
            old_byte, desired_byte, bit_mask, unstable_mask, choices, &stored_byte);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    *stored_byte_out = stored_byte;
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_stage_weak_program(struct fsim_device *device, size_t address_bytes,
                                                size_t length_bytes, struct choice_driver *choices,
                                                uint8_t *planned_bytes, uint8_t *planned_masks)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        const size_t sector = (address_bytes + index) / device->geometry.sector_size_bytes;
        if (device->weak_sectors[sector] == 0U) {
            continue;
        }
        const enum fsim_status status = fsim_select_weak_program_byte(
            device->storage[address_bytes + index], planned_bytes[index], &planned_masks[index],
            choices, &planned_bytes[index]);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_apply_weak_program(struct fsim_device *device, size_t address_bytes,
                                                const uint8_t *buffer, size_t length_bytes,
                                                struct choice_driver *choices)
{
    uint8_t *planned_bytes = malloc(length_bytes);
    uint8_t *planned_masks = malloc(length_bytes);
    if (planned_bytes == NULL || planned_masks == NULL) {
        free(planned_masks);
        free(planned_bytes);
        return FSIM_STATUS_NO_MEMORY;
    }

    memcpy(planned_bytes, &device->storage[address_bytes], length_bytes);
    memcpy(planned_masks, &device->unstable_masks[address_bytes], length_bytes);
    device->profile.program_bytes(planned_bytes, buffer, length_bytes, device->profile.context);
    const enum fsim_status stage_status = fsim_stage_weak_program(
        device, address_bytes, length_bytes, choices, planned_bytes, planned_masks);
    if (stage_status != FSIM_STATUS_OK) {
        free(planned_masks);
        free(planned_bytes);
        return stage_status;
    }

    memcpy(&device->storage[address_bytes], planned_bytes, length_bytes);
    memcpy(&device->unstable_masks[address_bytes], planned_masks, length_bytes);
    free(planned_masks);
    free(planned_bytes);
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_stage_torn_prefix(struct fsim_device *device, size_t address_bytes,
                                               size_t prefix_bytes, const uint8_t *desired_bytes,
                                               uint8_t *planned_bytes, uint8_t *planned_masks)
{
    for (size_t index = 0U; index < prefix_bytes; ++index) {
        const size_t sector = (address_bytes + index) / device->geometry.sector_size_bytes;
        if (device->weak_sectors[sector] == 0U) {
            planned_bytes[index] = desired_bytes[index];
            continue;
        }
        const enum fsim_status status = fsim_select_weak_program_byte(
            device->storage[address_bytes + index], desired_bytes[index], &planned_masks[index],
            device->torn_choices, &planned_bytes[index]);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_stage_interrupted_program_unit(
    struct fsim_device *device, size_t address_bytes, size_t unit_offset, size_t unit_size,
    const uint8_t *desired_bytes, uint8_t *planned_bytes, uint8_t *planned_masks)
{
    for (size_t index = 0U; index < unit_size; ++index) {
        const size_t byte_index = unit_offset + index;
        /* In resolution mode, a byte outside a weak sector keeps its stored value, and its
         * eligible bits are deferred once the request commits. */
        if (device->resolve_at_first_read &&
            !fsim_address_in_weak_sector(device, address_bytes + byte_index)) {
            continue;
        }
        const enum fsim_status status = fsim_select_weak_program_byte(
            device->storage[address_bytes + byte_index], desired_bytes[byte_index],
            &planned_masks[byte_index], device->torn_choices, &planned_bytes[byte_index]);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_prepare_torn_program(struct fsim_device *device, size_t address_bytes,
                                                  const uint8_t *buffer, size_t length_bytes,
                                                  uint8_t *planned_bytes, uint8_t *desired_bytes,
                                                  uint8_t *planned_masks,
                                                  size_t *interrupted_offset_out)
{
    const size_t unit_size = device->geometry.program_unit_bytes;
    const size_t unit_count = length_bytes / unit_size;
    uint32_t completed_units = 0U;
    enum fsim_status status =
        fsim_pick_value(device->torn_choices, (uint32_t)unit_count, &completed_units);
    if (status != FSIM_STATUS_OK) {
        return status;
    }

    memcpy(planned_bytes, &device->storage[address_bytes], length_bytes);
    memcpy(desired_bytes, planned_bytes, length_bytes);
    memcpy(planned_masks, &device->unstable_masks[address_bytes], length_bytes);
    device->profile.program_bytes(desired_bytes, buffer, length_bytes, device->profile.context);
    const size_t completed_bytes = (size_t)completed_units * unit_size;
    *interrupted_offset_out = completed_bytes;
    status = fsim_stage_torn_prefix(device, address_bytes, completed_bytes, desired_bytes,
                                    planned_bytes, planned_masks);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    return fsim_stage_interrupted_program_unit(device, address_bytes, completed_bytes, unit_size,
                                               desired_bytes, planned_bytes, planned_masks);
}

static enum fsim_status fsim_apply_torn_program(struct fsim_device *device, size_t address_bytes,
                                                const uint8_t *buffer, size_t length_bytes)
{
    const size_t unit_size = device->geometry.program_unit_bytes;
    const size_t unit_count = length_bytes / unit_size;
    if (unit_count > UINT32_MAX) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }

    uint8_t *planned_bytes = malloc(length_bytes);
    uint8_t *desired_bytes = malloc(length_bytes);
    uint8_t *planned_masks = malloc(length_bytes);
    if (planned_bytes == NULL || desired_bytes == NULL || planned_masks == NULL) {
        free(planned_masks);
        free(desired_bytes);
        free(planned_bytes);
        return FSIM_STATUS_NO_MEMORY;
    }

    size_t interrupted_offset_bytes = 0U;
    const enum fsim_status status =
        fsim_prepare_torn_program(device, address_bytes, buffer, length_bytes, planned_bytes,
                                  desired_bytes, planned_masks, &interrupted_offset_bytes);
    if (status != FSIM_STATUS_OK) {
        free(planned_masks);
        free(desired_bytes);
        free(planned_bytes);
        return status;
    }
    if (device->resolve_at_first_read) {
        fsim_defer_interrupted_unit(device, address_bytes, interrupted_offset_bytes, unit_size,
                                    desired_bytes);
    }

    memcpy(&device->storage[address_bytes], planned_bytes, length_bytes);
    memcpy(&device->unstable_masks[address_bytes], planned_masks, length_bytes);
    free(planned_masks);
    free(desired_bytes);
    free(planned_bytes);
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_apply_program_request(struct fsim_device *device, size_t address_bytes,
                                                   const uint8_t *buffer, size_t length_bytes,
                                                   struct choice_driver *choices, bool torn_is_due)
{
    if (torn_is_due) {
        if (device->torn_kind != FSIM_TORN_PROGRAM) {
            return FSIM_STATUS_INVALID_ARGUMENT;
        }
        return fsim_apply_torn_program(device, address_bytes, buffer, length_bytes);
    }
    if (fsim_range_touches_weak_sector(device, address_bytes, length_bytes)) {
        return fsim_apply_weak_program(device, address_bytes, buffer, length_bytes, choices);
    }
    device->profile.program_bytes(&device->storage[address_bytes], buffer, length_bytes,
                                  device->profile.context);
    return FSIM_STATUS_OK;
}

/* Applies a program request. In resolution mode, the deferred bytes of its range resolve first,
 * and a request that fails restores the range. */
static enum fsim_status
fsim_apply_program_request_resolving(struct fsim_device *device, size_t address_bytes,
                                     const uint8_t *buffer, size_t length_bytes,
                                     struct choice_driver *choices, bool torn_is_due)
{
    if (!device->resolve_at_first_read) {
        return fsim_apply_program_request(device, address_bytes, buffer, length_bytes, choices,
                                          torn_is_due);
    }

    struct fsim_snapshot snapshot = {0};
    enum fsim_status status = fsim_snapshot_take(device, address_bytes, length_bytes, &snapshot);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    status = fsim_resolve_deferred_range(device, address_bytes, length_bytes, choices);
    if (status == FSIM_STATUS_OK) {
        status = fsim_apply_program_request(device, address_bytes, buffer, length_bytes, choices,
                                            torn_is_due);
    }
    if (status != FSIM_STATUS_OK) {
        fsim_snapshot_restore(device, &snapshot);
    }
    fsim_snapshot_free(&snapshot);
    return status;
}

static FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_program_with_driver(struct fsim_device *device, size_t address_bytes, const uint8_t *buffer,
                         size_t length_bytes, struct choice_driver *choices)
{
    if (device == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->interrupted) {
        return FSIM_STATUS_DEVICE_INTERRUPTED;
    }
    const enum fsim_status validation_status =
        fsim_validate_program(device, address_bytes, buffer, length_bytes);
    if (validation_status != FSIM_STATUS_OK || length_bytes == 0U) {
        return validation_status;
    }

    uint64_t next_time_ns = 0U;
    const enum fsim_status operation_status = fsim_prepare_operation(
        device, device->timing.program_ns_per_byte, length_bytes, &next_time_ns);
    if (operation_status != FSIM_STATUS_OK) {
        return operation_status;
    }
    const bool clean_cut_is_due = fsim_clean_cut_is_due(device);
    if (clean_cut_is_due && device->clean_cut_phase == FSIM_CUT_PHASE_BEFORE) {
        device->interrupted = true;
        return FSIM_STATUS_POWER_CUT;
    }

    const bool torn_is_due = fsim_torn_operation_is_due(device);
    const enum fsim_status apply_status = fsim_apply_program_request_resolving(
        device, address_bytes, buffer, length_bytes, choices, torn_is_due);
    if (apply_status != FSIM_STATUS_OK) {
        if (torn_is_due && apply_status == FSIM_STATUS_CHOICE_ERROR) {
            fsim_clear_torn_fault(device);
        }
        return apply_status;
    }
    const enum fsim_status finish_status =
        torn_is_due ? fsim_finish_torn_operation(device, next_time_ns)
                    : fsim_finish_operation(device, next_time_ns, clean_cut_is_due);
    fsim_notify_operation(device, FSIM_TRACE_OPERATION_PROGRAM, address_bytes, length_bytes);
    return finish_status;
}

enum fsim_status fsim_program(struct fsim_device *device, size_t address_bytes,
                              const uint8_t *buffer, size_t length_bytes)
{
    return fsim_program_with_driver(device, address_bytes, buffer, length_bytes,
                                    device == NULL ? NULL : device->choices);
}

static enum fsim_status fsim_select_torn_erase_bit(uint8_t *stored_byte, uint8_t *unstable_mask,
                                                   uint8_t bit_mask, struct choice_driver *choices)
{
    uint32_t selected_state = 0U;
    const enum fsim_status status =
        fsim_pick_value(choices, FSIM_ERASE_BIT_STATE_COUNT, &selected_state);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    if (selected_state == FSIM_ERASE_BIT_ERASED) {
        *stored_byte |= bit_mask;
        *unstable_mask &= (uint8_t)~bit_mask;
    } else if (selected_state == FSIM_ERASE_BIT_UNSTABLE) {
        *unstable_mask |= bit_mask;
    }
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_select_torn_erase_byte(uint8_t *stored_byte, uint8_t *unstable_mask,
                                                    struct choice_driver *choices)
{
    for (uint32_t bit_index = 0U; bit_index < FSIM_BITS_PER_BYTE; ++bit_index) {
        const uint8_t bit_mask = (uint8_t)(1U << bit_index);
        const enum fsim_status status =
            fsim_select_torn_erase_bit(stored_byte, unstable_mask, bit_mask, choices);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_apply_torn_erase(struct fsim_device *device, size_t sector_index)
{
    const size_t sector_size = device->geometry.sector_size_bytes;
    const size_t sector_offset = sector_index * sector_size;
    uint8_t *planned_bytes = malloc(sector_size);
    uint8_t *planned_masks = malloc(sector_size);
    if (planned_bytes == NULL || planned_masks == NULL) {
        free(planned_masks);
        free(planned_bytes);
        return FSIM_STATUS_NO_MEMORY;
    }

    memcpy(planned_bytes, &device->storage[sector_offset], sector_size);
    memcpy(planned_masks, &device->unstable_masks[sector_offset], sector_size);
    for (size_t index = 0U; index < sector_size; ++index) {
        const enum fsim_status status = fsim_select_torn_erase_byte(
            &planned_bytes[index], &planned_masks[index], device->torn_choices);
        if (status != FSIM_STATUS_OK) {
            free(planned_masks);
            free(planned_bytes);
            return status;
        }
    }

    memcpy(&device->storage[sector_offset], planned_bytes, sector_size);
    memcpy(&device->unstable_masks[sector_offset], planned_masks, sector_size);
    device->weak_sectors[sector_index] = FSIM_WEAK_SECTOR_FLAG;
    free(planned_masks);
    free(planned_bytes);
    return FSIM_STATUS_OK;
}

/* Applies a torn erase of one sector. In resolution mode, the deferred bytes of the sector resolve
 * first. A failed erase restores them, and a completed erase forgets the last read values. */
static enum fsim_status fsim_apply_torn_erase_resolving(struct fsim_device *device,
                                                        size_t sector_index)
{
    if (!device->resolve_at_first_read) {
        return fsim_apply_torn_erase(device, sector_index);
    }

    const size_t sector_size = device->geometry.sector_size_bytes;
    const size_t sector_offset = sector_index * sector_size;
    struct fsim_snapshot snapshot = {0};
    enum fsim_status status = fsim_snapshot_take(device, sector_offset, sector_size, &snapshot);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    status = fsim_resolve_deferred_range(device, sector_offset, sector_size, device->choices);
    if (status == FSIM_STATUS_OK) {
        status = fsim_apply_torn_erase(device, sector_index);
    }
    if (status == FSIM_STATUS_OK) {
        fsim_clear_resolution_range(device, sector_offset, sector_size);
    } else {
        fsim_snapshot_restore(device, &snapshot);
    }
    fsim_snapshot_free(&snapshot);
    return status;
}

static enum fsim_status fsim_apply_erase_state(struct fsim_device *device, size_t sector_index,
                                               bool torn_is_due)
{
    const size_t sector_offset = sector_index * device->geometry.sector_size_bytes;
    if (torn_is_due) {
        if (device->torn_kind != FSIM_TORN_ERASE || device->torn_sector_index != sector_index) {
            return FSIM_STATUS_INVALID_ARGUMENT;
        }
        const enum fsim_status status = fsim_apply_torn_erase_resolving(device, sector_index);
        if (status == FSIM_STATUS_CHOICE_ERROR) {
            fsim_clear_torn_fault(device);
        }
        return status;
    }

    device->profile.erase_bytes(&device->storage[sector_offset], device->geometry.sector_size_bytes,
                                device->profile.context);
    memset(&device->unstable_masks[sector_offset], 0, device->geometry.sector_size_bytes);
    fsim_clear_resolution_range(device, sector_offset, device->geometry.sector_size_bytes);
    device->weak_sectors[sector_index] = 0U;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_erase_sector(struct fsim_device *device, size_t sector_index)
{
    if (device == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->interrupted) {
        return FSIM_STATUS_DEVICE_INTERRUPTED;
    }

    if (sector_index >= device->geometry.sector_count) {
        return FSIM_STATUS_OUT_OF_RANGE;
    }

    if (device->erase_counts[sector_index] == UINT64_MAX) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }

    uint64_t next_time_ns = 0U;
    const enum fsim_status operation_status =
        fsim_prepare_operation(device, device->timing.erase_ns_per_sector, 1U, &next_time_ns);
    if (operation_status != FSIM_STATUS_OK) {
        return operation_status;
    }
    const bool clean_cut_is_due = fsim_clean_cut_is_due(device);
    if (clean_cut_is_due && device->clean_cut_phase == FSIM_CUT_PHASE_BEFORE) {
        device->interrupted = true;
        return FSIM_STATUS_POWER_CUT;
    }

    const bool torn_is_due = fsim_torn_operation_is_due(device);
    const enum fsim_status erase_status = fsim_apply_erase_state(device, sector_index, torn_is_due);
    if (erase_status != FSIM_STATUS_OK) {
        return erase_status;
    }
    ++device->erase_counts[sector_index];
    const enum fsim_status finish_status =
        torn_is_due ? fsim_finish_torn_operation(device, next_time_ns)
                    : fsim_finish_operation(device, next_time_ns, clean_cut_is_due);
    fsim_notify_operation(device, FSIM_TRACE_OPERATION_ERASE,
                          (uint64_t)sector_index * device->geometry.sector_size_bytes,
                          device->geometry.sector_size_bytes);
    return finish_status;
}
