#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

/* Returns true when a non-empty, in-range request starts and ends in different program pages. */
static bool fsim_program_crosses_page(const struct fsim_device *device, size_t address_bytes,
                                      size_t length_bytes)
{
    const size_t page_bytes = device->profile.program_page_bytes;

    return page_bytes != 0U && length_bytes != 0U &&
           address_bytes / page_bytes != (address_bytes + length_bytes - 1U) / page_bytes;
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
    if (fsim_program_crosses_page(device, address_bytes, length_bytes)) {
        return FSIM_STATUS_INVALID_ARGUMENT;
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

/* Settles the unstable bits that a completed program requests to clear. The program has stored 0
 * in them, so only their marks go: the unstable mask keeps the bits whose request is 1. A byte left
 * with no unstable bit loses its last read value. */
static void fsim_settle_programmed_range(struct fsim_device *device, size_t address_bytes,
                                         const uint8_t *requested_bytes, size_t length_bytes)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        const size_t byte_index = address_bytes + index;
        device->unstable_masks[byte_index] &= requested_bytes[index];
        if (device->unstable_masks[byte_index] == 0U) {
            device->last_read_values[byte_index] = (uint8_t)FSIM_LAST_READ_NONE;
        }
    }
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
                                               uint8_t *planned_bytes, uint8_t *planned_masks,
                                               struct choice_driver *partial_choices)
{
    for (size_t index = 0U; index < prefix_bytes; ++index) {
        const size_t sector = (address_bytes + index) / device->geometry.sector_size_bytes;
        if (device->weak_sectors[sector] == 0U || device->profile.program_settles_unstable_bits) {
            planned_bytes[index] = desired_bytes[index];
            continue;
        }
        const enum fsim_status status = fsim_select_weak_program_byte(
            device->storage[address_bytes + index], desired_bytes[index], &planned_masks[index],
            partial_choices, &planned_bytes[index]);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    return FSIM_STATUS_OK;
}

static enum fsim_status
fsim_stage_interrupted_program_unit(const struct fsim_device *device, size_t address_bytes,
                                    size_t unit_offset, size_t unit_size,
                                    const uint8_t *desired_bytes, uint8_t *planned_bytes,
                                    uint8_t *planned_masks, struct choice_driver *partial_choices)
{
    for (size_t index = 0U; index < unit_size; ++index) {
        const size_t byte_index = unit_offset + index;
        /* In resolution mode, a byte outside a weak sector keeps its stored value, and its
         * eligible bits are deferred once the request commits. */
        if (device->resolve_at_first_access &&
            !fsim_address_in_weak_sector(device, address_bytes + byte_index)) {
            continue;
        }
        const enum fsim_status status = fsim_select_weak_program_byte(
            device->storage[address_bytes + byte_index], desired_bytes[byte_index],
            &planned_masks[byte_index], partial_choices, &planned_bytes[byte_index]);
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
                                                  size_t *interrupted_offset_out,
                                                  struct choice_driver *partial_choices)
{
    const size_t unit_size = device->geometry.program_unit_bytes;
    const size_t unit_count = length_bytes / unit_size;
    uint32_t completed_units = 0U;
    enum fsim_status status =
        fsim_pick_value(partial_choices, (uint32_t)unit_count, &completed_units);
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
                                    planned_bytes, planned_masks, partial_choices);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    return fsim_stage_interrupted_program_unit(device, address_bytes, completed_bytes, unit_size,
                                               desired_bytes, planned_bytes, planned_masks,
                                               partial_choices);
}

/* Applies a partial program whose draws come from `partial_choices`: the units before the
 * interrupted one complete, and the interrupted unit takes a state for each eligible bit. */
static enum fsim_status fsim_apply_torn_program(struct fsim_device *device, size_t address_bytes,
                                                const uint8_t *buffer, size_t length_bytes,
                                                struct choice_driver *partial_choices)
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
    const enum fsim_status status = fsim_prepare_torn_program(
        device, address_bytes, buffer, length_bytes, planned_bytes, desired_bytes, planned_masks,
        &interrupted_offset_bytes, partial_choices);
    if (status != FSIM_STATUS_OK) {
        free(planned_masks);
        free(desired_bytes);
        free(planned_bytes);
        return status;
    }
    if (device->resolve_at_first_access) {
        fsim_defer_interrupted_unit(device, address_bytes, interrupted_offset_bytes, unit_size,
                                    desired_bytes);
    }

    memcpy(&device->storage[address_bytes], planned_bytes, length_bytes);
    memcpy(&device->unstable_masks[address_bytes], planned_masks, length_bytes);
    if (device->profile.program_settles_unstable_bits) {
        fsim_settle_programmed_range(device, address_bytes, buffer, interrupted_offset_bytes);
    }
    free(planned_masks);
    free(desired_bytes);
    free(planned_bytes);
    return FSIM_STATUS_OK;
}

static enum fsim_status fsim_apply_program_request(struct fsim_device *device, size_t address_bytes,
                                                   const uint8_t *buffer, size_t length_bytes,
                                                   struct choice_driver *choices,
                                                   enum fsim_access_mode mode)
{
    if (mode == FSIM_ACCESS_TORN) {
        if (device->torn_kind != FSIM_TORN_PROGRAM) {
            return FSIM_STATUS_INVALID_ARGUMENT;
        }
        return fsim_apply_torn_program(device, address_bytes, buffer, length_bytes,
                                       device->torn_choices);
    }
    if (mode == FSIM_ACCESS_FAILED) {
        return fsim_apply_torn_program(device, address_bytes, buffer, length_bytes, choices);
    }
    const bool settles = device->profile.program_settles_unstable_bits;
    if (!settles && fsim_range_touches_weak_sector(device, address_bytes, length_bytes)) {
        return fsim_apply_weak_program(device, address_bytes, buffer, length_bytes, choices);
    }
    device->profile.program_bytes(&device->storage[address_bytes], buffer, length_bytes,
                                  device->profile.context);
    if (settles) {
        fsim_settle_programmed_range(device, address_bytes, buffer, length_bytes);
    }
    return FSIM_STATUS_OK;
}

/* Applies a program request. In resolution mode, the deferred bytes of its range resolve first,
 * and a request that fails restores the range. */
static enum fsim_status
fsim_apply_program_request_resolving(struct fsim_device *device, size_t address_bytes,
                                     const uint8_t *buffer, size_t length_bytes,
                                     struct choice_driver *choices, enum fsim_access_mode mode)
{
    if (!device->resolve_at_first_access) {
        return fsim_apply_program_request(device, address_bytes, buffer, length_bytes, choices,
                                          mode);
    }

    struct fsim_snapshot snapshot = {0};
    enum fsim_status status = fsim_snapshot_take(device, address_bytes, length_bytes, &snapshot);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    status = fsim_resolve_deferred_range(device, address_bytes, length_bytes, choices);
    if (status == FSIM_STATUS_OK) {
        status =
            fsim_apply_program_request(device, address_bytes, buffer, length_bytes, choices, mode);
    }
    if (status != FSIM_STATUS_OK) {
        fsim_snapshot_restore(device, &snapshot);
    }
    fsim_snapshot_free(&snapshot);
    return status;
}

/* Runs a started program: chooses its mode, applies it, and completes it. A failed program marks
 * each worn sector of its range weak. */
static enum fsim_status fsim_execute_program(struct fsim_device *device, size_t address_bytes,
                                             const uint8_t *buffer, size_t length_bytes,
                                             struct choice_driver *choices, uint64_t next_time_ns,
                                             bool clean_cut_is_due)
{
    enum fsim_access_mode mode = FSIM_ACCESS_NORMAL;
    enum fsim_status status = fsim_select_access_mode(
        choices, fsim_torn_operation_is_due(device),
        fsim_range_has_worn_sector(device, address_bytes, length_bytes), &mode);
    if (status == FSIM_STATUS_OK) {
        status = fsim_apply_program_request_resolving(device, address_bytes, buffer, length_bytes,
                                                      choices, mode);
    }
    if (status != FSIM_STATUS_OK) {
        if (mode == FSIM_ACCESS_TORN && status == FSIM_STATUS_CHOICE_ERROR) {
            fsim_clear_torn_fault(device);
        }
        return status;
    }
    if (mode == FSIM_ACCESS_FAILED) {
        fsim_mark_worn_sectors_weak(device, address_bytes, length_bytes);
    }
    const enum fsim_status finish_status =
        fsim_finish_access(device, mode, next_time_ns, clean_cut_is_due);
    fsim_notify_operation(device, FSIM_TRACE_OPERATION_PROGRAM, address_bytes, length_bytes,
                          finish_status);
    return finish_status;
}

FSIM_WARN_UNUSED_RESULT enum fsim_status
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
    if (fsim_program_capture_is_due(device)) {
        return fsim_program_capture_store(device, address_bytes, buffer, length_bytes);
    }
    const bool clean_cut_is_due = fsim_clean_cut_is_due(device);
    if (clean_cut_is_due && device->clean_cut_phase == FSIM_CUT_PHASE_BEFORE) {
        device->interrupted = true;
        return FSIM_STATUS_POWER_CUT;
    }
    return fsim_execute_program(device, address_bytes, buffer, length_bytes, choices, next_time_ns,
                                clean_cut_is_due);
}

enum fsim_status fsim_program(struct fsim_device *device, size_t address_bytes,
                              const uint8_t *buffer, size_t length_bytes)
{
    return fsim_program_with_driver(device, address_bytes, buffer, length_bytes,
                                    device == NULL ? NULL : device->choices);
}
