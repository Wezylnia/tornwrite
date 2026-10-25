#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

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

/* Applies the states of a torn erase to a sector, one draw per bit from `partial_choices`, and
 * marks the sector weak. The device changes only when every draw succeeds. */
static enum fsim_status fsim_apply_torn_erase(struct fsim_device *device, size_t sector_index,
                                              struct choice_driver *partial_choices)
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
            &planned_bytes[index], &planned_masks[index], partial_choices);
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
                                                        size_t sector_index,
                                                        struct choice_driver *partial_choices)
{
    if (!device->resolve_at_first_read) {
        return fsim_apply_torn_erase(device, sector_index, partial_choices);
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
        status = fsim_apply_torn_erase(device, sector_index, partial_choices);
    }
    if (status == FSIM_STATUS_OK) {
        fsim_clear_resolution_range(device, sector_offset, sector_size);
    } else {
        fsim_snapshot_restore(device, &snapshot);
    }
    fsim_snapshot_free(&snapshot);
    return status;
}

/* Applies an erase in the given mode. A torn erase takes its states from the armed driver, and a
 * failed erase takes them from the device's driver. */
static enum fsim_status fsim_apply_erase_state(struct fsim_device *device, size_t sector_index,
                                               enum fsim_access_mode mode)
{
    const size_t sector_offset = sector_index * device->geometry.sector_size_bytes;
    if (mode == FSIM_ACCESS_TORN) {
        if (device->torn_kind != FSIM_TORN_ERASE || device->torn_sector_index != sector_index) {
            return FSIM_STATUS_INVALID_ARGUMENT;
        }
        const enum fsim_status status =
            fsim_apply_torn_erase_resolving(device, sector_index, device->torn_choices);
        if (status == FSIM_STATUS_CHOICE_ERROR) {
            fsim_clear_torn_fault(device);
        }
        return status;
    }
    if (mode == FSIM_ACCESS_FAILED) {
        return fsim_apply_torn_erase_resolving(device, sector_index, device->choices);
    }

    device->profile.erase_bytes(&device->storage[sector_offset], device->geometry.sector_size_bytes,
                                device->profile.context);
    memset(&device->unstable_masks[sector_offset], 0, device->geometry.sector_size_bytes);
    fsim_clear_resolution_range(device, sector_offset, device->geometry.sector_size_bytes);
    device->weak_sectors[sector_index] = 0U;
    return FSIM_STATUS_OK;
}

/* Checks an erase and starts it: validates the sector, advances the clock, and stops before the
 * operation when a clean cut is due before it. Returns OK when the erase can run. */
static enum fsim_status fsim_begin_erase(struct fsim_device *device, size_t sector_index,
                                         uint64_t *next_time_ns_out, bool *clean_cut_is_due_out)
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

    const enum fsim_status operation_status =
        fsim_prepare_operation(device, device->timing.erase_ns_per_sector, 1U, next_time_ns_out);
    if (operation_status != FSIM_STATUS_OK) {
        return operation_status;
    }
    *clean_cut_is_due_out = fsim_clean_cut_is_due(device);
    if (*clean_cut_is_due_out && device->clean_cut_phase == FSIM_CUT_PHASE_BEFORE) {
        device->interrupted = true;
        return FSIM_STATUS_POWER_CUT;
    }
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_erase_sector(struct fsim_device *device, size_t sector_index)
{
    uint64_t next_time_ns = 0U;
    bool clean_cut_is_due = false;
    const enum fsim_status begin_status =
        fsim_begin_erase(device, sector_index, &next_time_ns, &clean_cut_is_due);
    if (begin_status != FSIM_STATUS_OK) {
        return begin_status;
    }

    enum fsim_access_mode mode = FSIM_ACCESS_NORMAL;
    enum fsim_status erase_status =
        fsim_select_access_mode(device->choices, fsim_torn_operation_is_due(device),
                                fsim_sector_is_worn(device, sector_index), &mode);
    if (erase_status == FSIM_STATUS_OK) {
        erase_status = fsim_apply_erase_state(device, sector_index, mode);
    }
    if (erase_status != FSIM_STATUS_OK) {
        return erase_status;
    }
    ++device->erase_counts[sector_index];
    const enum fsim_status finish_status =
        fsim_finish_access(device, mode, next_time_ns, clean_cut_is_due);
    fsim_notify_operation(device, FSIM_TRACE_OPERATION_ERASE,
                          (uint64_t)sector_index * device->geometry.sector_size_bytes,
                          device->geometry.sector_size_bytes, finish_status);
    return finish_status;
}
