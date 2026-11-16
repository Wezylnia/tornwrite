#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

/* The rule that chooses the bit states of a torn erase: the three-state rule of a profile without a
 * pre-program erase, or the rule of the pre-program or the erase phase. */
enum fsim_torn_bit_rule {
    FSIM_TORN_BIT_THREE_STATE = 0,
    FSIM_TORN_BIT_PRE_PROGRAM = 1,
    FSIM_TORN_BIT_ERASE_PHASE = 2
};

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

/* Chooses the state of one bit in the pre-program phase: it keeps its old value, or it is
 * programmed to 0. A program does not settle an unstable bit, so its unstable mark stays. */
static enum fsim_status fsim_select_pre_program_bit(uint8_t *stored_byte, uint8_t bit_mask,
                                                    struct choice_driver *choices)
{
    uint32_t selected_state = 0U;
    const enum fsim_status status =
        fsim_pick_value(choices, FSIM_PRE_PROGRAM_BIT_STATE_COUNT, &selected_state);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    if (selected_state == FSIM_PRE_PROGRAM_BIT_PROGRAMMED) {
        *stored_byte &= (uint8_t)~bit_mask;
    }
    return FSIM_STATUS_OK;
}

/* Chooses the state of one bit in the erase phase, where every bit starts at 0: the bit reads 0,
 * reads 1, or is unstable. An unstable bit stays stored at 0. */
static enum fsim_status fsim_select_erase_phase_bit(uint8_t *stored_byte, uint8_t *unstable_mask,
                                                    uint8_t bit_mask, struct choice_driver *choices)
{
    uint32_t selected_state = 0U;
    const enum fsim_status status =
        fsim_pick_value(choices, FSIM_ERASE_PHASE_BIT_STATE_COUNT, &selected_state);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    *unstable_mask &= (uint8_t)~bit_mask;
    if (selected_state == FSIM_ERASE_PHASE_BIT_READS_ONE) {
        *stored_byte |= bit_mask;
    } else if (selected_state == FSIM_ERASE_PHASE_BIT_UNSTABLE) {
        *unstable_mask |= bit_mask;
    }
    return FSIM_STATUS_OK;
}

/* Chooses the state of one bit of a byte and its unstable mask with `rule`. */
static enum fsim_status fsim_select_bit(enum fsim_torn_bit_rule rule, uint8_t *stored_byte,
                                        uint8_t *unstable_mask, uint8_t bit_mask,
                                        struct choice_driver *choices)
{
    if (rule == FSIM_TORN_BIT_PRE_PROGRAM) {
        return fsim_select_pre_program_bit(stored_byte, bit_mask, choices);
    }
    if (rule == FSIM_TORN_BIT_ERASE_PHASE) {
        return fsim_select_erase_phase_bit(stored_byte, unstable_mask, bit_mask, choices);
    }
    return fsim_select_torn_erase_bit(stored_byte, unstable_mask, bit_mask, choices);
}

/* Chooses the state of each bit of one byte, least-significant bit first, with `rule`. */
static enum fsim_status fsim_select_byte_bits(uint8_t *stored_byte, uint8_t *unstable_mask,
                                              enum fsim_torn_bit_rule rule,
                                              struct choice_driver *choices)
{
    for (uint32_t bit_index = 0U; bit_index < FSIM_BITS_PER_BYTE; ++bit_index) {
        const uint8_t bit_mask = (uint8_t)(1U << bit_index);
        const enum fsim_status status =
            fsim_select_bit(rule, stored_byte, unstable_mask, bit_mask, choices);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    return FSIM_STATUS_OK;
}

/* Chooses the state of each bit of the planned bytes of a sector, in increasing byte order, with
 * `rule`. */
static enum fsim_status fsim_select_sector_bits(uint8_t *planned_bytes, uint8_t *planned_masks,
                                                size_t sector_size_bytes,
                                                enum fsim_torn_bit_rule rule,
                                                struct choice_driver *choices)
{
    for (size_t index = 0U; index < sector_size_bytes; ++index) {
        const enum fsim_status status =
            fsim_select_byte_bits(&planned_bytes[index], &planned_masks[index], rule, choices);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    return FSIM_STATUS_OK;
}

/* Plans the states of a torn erase of a profile with a pre-program erase: a phase draw, then the
 * per-bit draws of the pre-program or the erase phase. The recovery phase sets every bit to 1 and
 * draws no bit state. The planned bytes and masks hold the sector before the erase.
 * `marks_weak_out` is false for the pre-program phase, which leaves the weak mark of the sector as
 * it was, and true for the other phases. */
static enum fsim_status fsim_plan_pre_program_erase(uint8_t *planned_bytes, uint8_t *planned_masks,
                                                    size_t sector_size_bytes,
                                                    struct choice_driver *choices,
                                                    bool *marks_weak_out)
{
    uint32_t phase = 0U;
    const enum fsim_status status = fsim_pick_value(choices, FSIM_ERASE_PHASE_COUNT, &phase);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    *marks_weak_out = phase != FSIM_ERASE_PHASE_PRE_PROGRAM;
    if (phase == FSIM_ERASE_PHASE_PRE_PROGRAM) {
        return fsim_select_sector_bits(planned_bytes, planned_masks, sector_size_bytes,
                                       FSIM_TORN_BIT_PRE_PROGRAM, choices);
    }
    if (phase == FSIM_ERASE_PHASE_ERASE) {
        /* The pre-program phase has set every bit of the sector to 0 before the erase starts. */
        memset(planned_bytes, 0, sector_size_bytes);
        memset(planned_masks, 0, sector_size_bytes);
        return fsim_select_sector_bits(planned_bytes, planned_masks, sector_size_bytes,
                                       FSIM_TORN_BIT_ERASE_PHASE, choices);
    }
    memset(planned_bytes, (int)FSIM_GENERIC_NOR_ERASED_VALUE, sector_size_bytes);
    memset(planned_masks, 0, sector_size_bytes);
    return FSIM_STATUS_OK;
}

/* Plans the states of a torn erase of a sector: the phase rule for a profile with a pre-program
 * erase, and the three-state rule for any other profile. `marks_weak_out` says whether the erase
 * marks the sector weak, as fsim_plan_pre_program_erase describes. */
static enum fsim_status fsim_plan_torn_erase(const struct fsim_profile *profile,
                                             uint8_t *planned_bytes, uint8_t *planned_masks,
                                             size_t sector_size_bytes,
                                             struct choice_driver *choices, bool *marks_weak_out)
{
    if (profile->erase_starts_with_pre_program) {
        return fsim_plan_pre_program_erase(planned_bytes, planned_masks, sector_size_bytes, choices,
                                           marks_weak_out);
    }
    *marks_weak_out = true;
    return fsim_select_sector_bits(planned_bytes, planned_masks, sector_size_bytes,
                                   FSIM_TORN_BIT_THREE_STATE, choices);
}

/* Applies the states of a torn erase to a sector. The states follow the phase rule for a profile
 * with a pre-program erase, and the three-state rule otherwise. The sector is marked weak when the
 * plan marks it, or in every phase when `failed` says the erase failed. The device changes only
 * when every draw succeeds. */
static enum fsim_status fsim_apply_torn_erase(struct fsim_device *device, size_t sector_index,
                                              struct choice_driver *partial_choices, bool failed)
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
    bool marks_weak = true;
    const enum fsim_status status = fsim_plan_torn_erase(
        &device->profile, planned_bytes, planned_masks, sector_size, partial_choices, &marks_weak);
    if (status == FSIM_STATUS_OK) {
        memcpy(&device->storage[sector_offset], planned_bytes, sector_size);
        memcpy(&device->unstable_masks[sector_offset], planned_masks, sector_size);
        if (failed || marks_weak) {
            device->weak_sectors[sector_index] = FSIM_WEAK_SECTOR_FLAG;
        }
    }
    free(planned_masks);
    free(planned_bytes);
    return status;
}

/* Applies the erase of one sector in resolution mode, after its deferred bytes have resolved. An
 * interrupted erase of a device that resolves erases defers the bytes of the sector; any other
 * erase applies its per-bit states, as fsim_apply_torn_erase describes for `failed`. Either way the
 * deferred bits and the last read values of the sector are replaced. */
static enum fsim_status fsim_apply_resolving_erase(struct fsim_device *device, size_t sector_index,
                                                   struct choice_driver *partial_choices,
                                                   bool failed)
{
    const size_t sector_size = device->geometry.sector_size_bytes;
    const size_t sector_offset = sector_index * sector_size;
    if (device->resolve_erases_at_first_access && !failed) {
        fsim_clear_resolution_range(device, sector_offset, sector_size);
        return fsim_defer_interrupted_erase(device, sector_index, partial_choices);
    }

    const enum fsim_status status =
        fsim_apply_torn_erase(device, sector_index, partial_choices, failed);
    if (status == FSIM_STATUS_OK) {
        fsim_clear_resolution_range(device, sector_offset, sector_size);
    }
    return status;
}

/* Applies a torn erase of one sector, as fsim_apply_torn_erase describes for `failed`. In
 * resolution mode, the deferred bytes of the sector resolve first. A failed request restores them,
 * and a completed erase forgets the last read values. */
static enum fsim_status fsim_apply_torn_erase_resolving(struct fsim_device *device,
                                                        size_t sector_index,
                                                        struct choice_driver *partial_choices,
                                                        bool failed)
{
    if (!device->resolve_at_first_access) {
        return fsim_apply_torn_erase(device, sector_index, partial_choices, failed);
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
        status = fsim_apply_resolving_erase(device, sector_index, partial_choices, failed);
    }
    if (status != FSIM_STATUS_OK) {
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
            fsim_apply_torn_erase_resolving(device, sector_index, device->torn_choices, false);
        if (status == FSIM_STATUS_CHOICE_ERROR) {
            fsim_clear_torn_fault(device);
        }
        return status;
    }
    if (mode == FSIM_ACCESS_FAILED) {
        return fsim_apply_torn_erase_resolving(device, sector_index, device->choices, true);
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
