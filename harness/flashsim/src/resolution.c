#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

enum fsim_status fsim_device_resolve_at_first_access(struct fsim_device *device,
                                                     uint32_t max_value_changes)
{
    if (device == NULL || device->stats.operation_count != 0U) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    device->resolve_at_first_access = true;
    device->max_value_changes = max_value_changes;
    device->value_change_count = 0U;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_set_max_mixed_bytes(struct fsim_device *device,
                                                 uint32_t max_mixed_bytes)
{
    if (device == NULL || device->stats.operation_count != 0U ||
        (max_mixed_bytes != 0U && !device->resolve_at_first_access)) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    device->max_mixed_bytes = max_mixed_bytes;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_resolve_erases_at_first_access(struct fsim_device *device,
                                                            uint32_t max_erase_deviations)
{
    if (device == NULL || device->stats.operation_count != 0U || !device->resolve_at_first_access) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->profile.erase_starts_with_pre_program) {
        return FSIM_STATUS_UNSUPPORTED_PROFILE;
    }

    device->resolve_erases_at_first_access = true;
    device->max_erase_deviations = max_erase_deviations;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_hold_reads_until_released(struct fsim_device *device)
{
    if (device == NULL || device->stats.operation_count != 0U || !device->resolve_at_first_access) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    device->hold_reads_until_released = true;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_release_held_reads(struct fsim_device *device)
{
    if (device == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    memset(device->read_holds, 0, device->size_bytes);
    return FSIM_STATUS_OK;
}

/* Stores the unstable bits of a byte at the value opposite to the one that its last read drew,
 * then clears its unstable mask and its last read value. */
static void fsim_settle_byte(struct fsim_device *device, size_t byte_index)
{
    const uint8_t unstable_mask = device->unstable_masks[byte_index];
    if (device->last_read_values[byte_index] == FSIM_LAST_READ_ZERO) {
        device->storage[byte_index] |= unstable_mask;
    } else {
        device->storage[byte_index] &= (uint8_t)~unstable_mask;
    }
    device->unstable_masks[byte_index] = 0U;
    device->last_read_values[byte_index] = (uint8_t)FSIM_LAST_READ_NONE;
    device->read_holds[byte_index] = 0U;
}

enum fsim_status fsim_device_settle_read_unstable_bytes(struct fsim_device *device,
                                                        size_t *settled_count_out)
{
    if (device == NULL || settled_count_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    size_t settled_count = 0U;
    for (size_t byte_index = 0U; byte_index < device->size_bytes; ++byte_index) {
        if (device->last_read_values[byte_index] != FSIM_LAST_READ_NONE) {
            fsim_settle_byte(device, byte_index);
            ++settled_count;
        }
    }
    *settled_count_out = settled_count;
    return FSIM_STATUS_OK;
}

bool fsim_address_in_weak_sector(const struct fsim_device *device, size_t address_bytes)
{
    return device->weak_sectors[address_bytes / device->geometry.sector_size_bytes] != 0U;
}

/* Returns a heap copy of `length_bytes` bytes from `source`, or NULL when allocation fails. */
static uint8_t *fsim_duplicate_range(const uint8_t *source, size_t length_bytes)
{
    uint8_t *copy = malloc(length_bytes);
    if (copy != NULL) {
        memcpy(copy, source, length_bytes);
    }
    return copy;
}

void fsim_snapshot_free(struct fsim_snapshot *snapshot)
{
    free(snapshot->stored_bytes);
    free(snapshot->unstable_masks);
    free(snapshot->deferred_masks);
    free(snapshot->last_read_values);
    free(snapshot->read_holds);
    free(snapshot->erase_bases);
    snapshot->stored_bytes = NULL;
    snapshot->unstable_masks = NULL;
    snapshot->deferred_masks = NULL;
    snapshot->last_read_values = NULL;
    snapshot->erase_bases = NULL;
    snapshot->read_holds = NULL;
}

enum fsim_status fsim_snapshot_take(const struct fsim_device *device, size_t address_bytes,
                                    size_t length_bytes, struct fsim_snapshot *snapshot_out)
{
    snapshot_out->address_bytes = address_bytes;
    snapshot_out->length_bytes = length_bytes;
    snapshot_out->value_change_count = device->value_change_count;
    snapshot_out->mixed_byte_count = device->mixed_byte_count;
    snapshot_out->erase_deviation_count = device->erase_deviation_count;
    snapshot_out->stored_bytes =
        fsim_duplicate_range(&device->storage[address_bytes], length_bytes);
    snapshot_out->unstable_masks =
        fsim_duplicate_range(&device->unstable_masks[address_bytes], length_bytes);
    snapshot_out->deferred_masks =
        fsim_duplicate_range(&device->deferred_masks[address_bytes], length_bytes);
    snapshot_out->last_read_values =
        fsim_duplicate_range(&device->last_read_values[address_bytes], length_bytes);
    snapshot_out->erase_bases =
        fsim_duplicate_range(&device->erase_bases[address_bytes], length_bytes);
    snapshot_out->read_holds =
        fsim_duplicate_range(&device->read_holds[address_bytes], length_bytes);
    if (snapshot_out->stored_bytes == NULL || snapshot_out->unstable_masks == NULL ||
        snapshot_out->deferred_masks == NULL || snapshot_out->last_read_values == NULL ||
        snapshot_out->erase_bases == NULL || snapshot_out->read_holds == NULL) {
        fsim_snapshot_free(snapshot_out);
        return FSIM_STATUS_NO_MEMORY;
    }
    return FSIM_STATUS_OK;
}

void fsim_snapshot_restore(struct fsim_device *device, const struct fsim_snapshot *snapshot)
{
    const size_t address_bytes = snapshot->address_bytes;
    const size_t length_bytes = snapshot->length_bytes;
    memcpy(&device->storage[address_bytes], snapshot->stored_bytes, length_bytes);
    memcpy(&device->unstable_masks[address_bytes], snapshot->unstable_masks, length_bytes);
    memcpy(&device->deferred_masks[address_bytes], snapshot->deferred_masks, length_bytes);
    memcpy(&device->last_read_values[address_bytes], snapshot->last_read_values, length_bytes);
    memcpy(&device->erase_bases[address_bytes], snapshot->erase_bases, length_bytes);
    memcpy(&device->read_holds[address_bytes], snapshot->read_holds, length_bytes);
    device->value_change_count = snapshot->value_change_count;
    device->mixed_byte_count = snapshot->mixed_byte_count;
    device->erase_deviation_count = snapshot->erase_deviation_count;
}

void fsim_clear_resolution_range(struct fsim_device *device, size_t address_bytes,
                                 size_t length_bytes)
{
    memset(&device->deferred_masks[address_bytes], 0, length_bytes);
    memset(&device->last_read_values[address_bytes], 0, length_bytes);
    memset(&device->erase_bases[address_bytes], 0, length_bytes);
    memset(&device->read_holds[address_bytes], 0, length_bytes);
}

/* Returns the number of set bits of `mask`. */
static uint32_t fsim_count_bits(uint8_t mask)
{
    uint32_t count = 0U;
    for (uint32_t bit_index = 0U; bit_index < FSIM_BITS_PER_BYTE; ++bit_index) {
        count += ((uint32_t)mask >> bit_index) & 1U;
    }
    return count;
}

/* Returns the bound of the state draw of a deferred byte. The mixed state is part of it while the
 * device has taken fewer mixed bytes than its bound and the byte has at least two deferred bits. */
static uint32_t fsim_deferred_state_count(const struct fsim_device *device, uint8_t deferred_mask)
{
    const bool mixed_is_possible = device->mixed_byte_count < device->max_mixed_bytes &&
                                   fsim_count_bits(deferred_mask) >= FSIM_MIXED_MIN_DEFERRED_BITS;
    return mixed_is_possible ? FSIM_PROGRAM_BIT_STATE_COUNT_WITH_MIXED
                             : FSIM_PROGRAM_BIT_STATE_COUNT;
}

/* Returns the bits of `deferred_mask` that the subset numbered `subset` selects. Bit i of the
 * number stands for the i-th lowest set bit of the mask. */
static uint8_t fsim_select_deferred_bits(uint8_t deferred_mask, uint32_t subset)
{
    uint8_t selected_bits = 0U;
    uint32_t rank = 0U;
    for (uint32_t bit_index = 0U; bit_index < FSIM_BITS_PER_BYTE; ++bit_index) {
        const uint8_t bit_mask = (uint8_t)(1U << bit_index);
        if ((deferred_mask & bit_mask) == 0U) {
            continue;
        }
        if (((subset >> rank) & 1U) != 0U) {
            selected_bits |= bit_mask;
        }
        ++rank;
    }
    return selected_bits;
}

/* Resolves a mixed byte with one more draw: one of the subsets of its deferred bits except none and
 * all, numbered from 1. The bits of the subset are programmed, and the other deferred bits keep
 * their value. The byte counts as taken only when the draw succeeds. */
static enum fsim_status fsim_resolve_mixed_byte(struct fsim_device *device, size_t byte_index,
                                                struct choice_driver *choices)
{
    const uint8_t deferred_mask = device->deferred_masks[byte_index];
    const uint32_t subset_count =
        (1U << fsim_count_bits(deferred_mask)) - FSIM_MIXED_EXCLUDED_SUBSETS;
    uint32_t draw = 0U;
    const enum fsim_status status = fsim_pick_value(choices, subset_count, &draw);
    if (status != FSIM_STATUS_OK) {
        return status;
    }

    device->storage[byte_index] &= (uint8_t)~fsim_select_deferred_bits(deferred_mask, draw + 1U);
    ++device->mixed_byte_count;
    return FSIM_STATUS_OK;
}

/* Resolves the deferred bits of one byte of an interrupted program with one state draw: unchanged
 * keeps them at one, programmed clears them to zero, unstable marks them for the reads of the byte,
 * and mixed, when it is possible, programs a subset of them. */
static enum fsim_status fsim_resolve_program_deferred_byte(struct fsim_device *device,
                                                           size_t byte_index,
                                                           struct choice_driver *choices)
{
    const uint8_t deferred_mask = device->deferred_masks[byte_index];
    uint32_t selected_state = 0U;
    enum fsim_status status =
        fsim_pick_value(choices, fsim_deferred_state_count(device, deferred_mask), &selected_state);
    if (status == FSIM_STATUS_OK && selected_state == FSIM_PROGRAM_BIT_MIXED) {
        status = fsim_resolve_mixed_byte(device, byte_index, choices);
    }
    if (status != FSIM_STATUS_OK) {
        return status;
    }

    device->deferred_masks[byte_index] = 0U;
    if (selected_state == FSIM_PROGRAM_BIT_PROGRAMMED) {
        device->storage[byte_index] &= (uint8_t)~deferred_mask;
    } else if (selected_state == FSIM_PROGRAM_BIT_UNSTABLE) {
        device->unstable_masks[byte_index] |= deferred_mask;
    }
    return FSIM_STATUS_OK;
}

/* Draws the outcome of a deferred byte of an interrupted erase: the base with no draw once the
 * device has taken its deviations, and otherwise the base, the other result or unstable. Returns
 * the draw's status; `outcome_out` is set only on success. */
static enum fsim_status fsim_draw_erase_outcome(const struct fsim_device *device,
                                                struct choice_driver *choices,
                                                uint32_t *outcome_out)
{
    if (device->erase_deviation_count >= device->max_erase_deviations) {
        *outcome_out = FSIM_ERASE_OUTCOME_BASE;
        return FSIM_STATUS_OK;
    }
    return fsim_pick_value(choices, FSIM_ERASE_OUTCOME_COUNT, outcome_out);
}

/* Resolves one deferred byte of an interrupted erase. The erased result sets the deferred bits and
 * clears the unstable marks, the unchanged result keeps the byte, and the unstable outcome marks
 * the deferred bits. Each outcome other than the base counts as a deviation once the draw succeeds.
 */
static enum fsim_status fsim_resolve_erase_deferred_byte(struct fsim_device *device,
                                                         size_t byte_index,
                                                         struct choice_driver *choices)
{
    uint32_t outcome = FSIM_ERASE_OUTCOME_BASE;
    const enum fsim_status status = fsim_draw_erase_outcome(device, choices, &outcome);
    if (status != FSIM_STATUS_OK) {
        return status;
    }

    const bool base_is_erased = device->erase_bases[byte_index] == FSIM_ERASE_BASE_ERASED;
    const bool result_is_erased = base_is_erased == (outcome == FSIM_ERASE_OUTCOME_BASE);
    if (outcome == FSIM_ERASE_OUTCOME_UNSTABLE) {
        device->unstable_masks[byte_index] |= device->deferred_masks[byte_index];
    } else if (result_is_erased) {
        device->storage[byte_index] |= device->deferred_masks[byte_index];
        device->unstable_masks[byte_index] = 0U;
    }
    if (outcome != FSIM_ERASE_OUTCOME_BASE) {
        ++device->erase_deviation_count;
    }
    device->deferred_masks[byte_index] = 0U;
    device->erase_bases[byte_index] = (uint8_t)FSIM_ERASE_BASE_NONE;
    return FSIM_STATUS_OK;
}

/* Resolves the deferred bits of one byte: the outcome draw of an interrupted erase, or the state
 * draw of an interrupted program. */
static enum fsim_status fsim_resolve_deferred_byte(struct fsim_device *device, size_t byte_index,
                                                   struct choice_driver *choices)
{
    if (device->erase_bases[byte_index] != FSIM_ERASE_BASE_NONE) {
        return fsim_resolve_erase_deferred_byte(device, byte_index, choices);
    }
    return fsim_resolve_program_deferred_byte(device, byte_index, choices);
}

enum fsim_status fsim_resolve_deferred_range(struct fsim_device *device, size_t address_bytes,
                                             size_t length_bytes, struct choice_driver *choices)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        const size_t byte_index = address_bytes + index;
        if (device->deferred_masks[byte_index] == 0U) {
            continue;
        }
        const enum fsim_status status = fsim_resolve_deferred_byte(device, byte_index, choices);
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    return FSIM_STATUS_OK;
}

/* A byte outside a weak sector keeps its stored value; its eligible bits, stored as one and
 * requested as zero, become deferred. `desired_bytes` holds the completed program result of the
 * whole request, so `desired_bytes[unit_offset_bytes + index]` belongs to the interrupted unit. */
void fsim_defer_interrupted_unit(struct fsim_device *device, size_t address_bytes,
                                 size_t unit_offset_bytes, size_t unit_size_bytes,
                                 const uint8_t *desired_bytes)
{
    for (size_t index = 0U; index < unit_size_bytes; ++index) {
        const size_t byte_index = address_bytes + unit_offset_bytes + index;
        if (fsim_address_in_weak_sector(device, byte_index)) {
            continue;
        }
        const uint8_t eligible_bits = (uint8_t)(device->storage[byte_index] &
                                                (uint8_t)~desired_bytes[unit_offset_bytes + index]);
        device->deferred_masks[byte_index] |= eligible_bits;
    }
}

enum fsim_status fsim_defer_interrupted_erase(struct fsim_device *device, size_t sector_index,
                                              struct choice_driver *choices)
{
    uint32_t base_draw = 0U;
    const enum fsim_status status =
        fsim_pick_value(choices, FSIM_ERASE_BASE_STATE_COUNT, &base_draw);
    if (status != FSIM_STATUS_OK) {
        return status;
    }

    const enum fsim_erase_base base = base_draw == FSIM_ERASE_BASE_DRAW_ERASED
                                          ? FSIM_ERASE_BASE_ERASED
                                          : FSIM_ERASE_BASE_UNCHANGED;
    const size_t sector_offset = sector_index * device->geometry.sector_size_bytes;
    for (size_t index = 0U; index < device->geometry.sector_size_bytes; ++index) {
        const size_t byte_index = sector_offset + index;
        const uint8_t differing_bits =
            (uint8_t)(device->storage[byte_index] ^ FSIM_GENERIC_NOR_ERASED_VALUE);
        if (differing_bits != 0U) {
            device->deferred_masks[byte_index] = differing_bits;
            device->erase_bases[byte_index] = (uint8_t)base;
        } else if (base == FSIM_ERASE_BASE_ERASED) {
            device->unstable_masks[byte_index] = 0U;
        }
    }
    device->weak_sectors[sector_index] = FSIM_WEAK_SECTOR_FLAG;
    return FSIM_STATUS_OK;
}

/* Draws the value that a read of an unstable byte observes. A byte with a last value keeps that
 * value without a draw once the change count reaches its bound, and while its read is held. */
static enum fsim_status fsim_draw_unstable_value(struct fsim_device *device, size_t byte_index,
                                                 struct choice_driver *choices, uint32_t *value_out)
{
    const bool has_last_value = device->last_read_values[byte_index] != FSIM_LAST_READ_NONE;
    const bool read_is_held = device->read_holds[byte_index] != 0U;
    if (has_last_value &&
        (device->value_change_count == device->max_value_changes || read_is_held)) {
        *value_out = device->last_read_values[byte_index] == FSIM_LAST_READ_ONE ? 1U : 0U;
        return FSIM_STATUS_OK;
    }

    const enum fsim_status status =
        fsim_pick_value(choices, FSIM_UNSTABLE_READ_VALUE_COUNT, value_out);
    if (status != FSIM_STATUS_OK) {
        return status;
    }

    const uint8_t drawn_value =
        (uint8_t)(*value_out == 0U ? FSIM_LAST_READ_ZERO : FSIM_LAST_READ_ONE);
    if (has_last_value && device->last_read_values[byte_index] != drawn_value) {
        ++device->value_change_count;
    }
    device->last_read_values[byte_index] = drawn_value;
    device->read_holds[byte_index] = device->hold_reads_until_released ? 1U : 0U;
    return FSIM_STATUS_OK;
}

/* Returns the value that a read observes for one byte. The stored bits are kept, and each
 * unstable bit takes the value drawn for the byte. */
static enum fsim_status fsim_observe_byte(struct fsim_device *device, size_t byte_index,
                                          struct choice_driver *choices, uint8_t *observed_out)
{
    const uint8_t stored_byte = device->storage[byte_index];
    const uint8_t unstable_mask = device->unstable_masks[byte_index];
    if (unstable_mask == 0U) {
        *observed_out = stored_byte;
        return FSIM_STATUS_OK;
    }

    uint32_t value = 0U;
    const enum fsim_status status = fsim_draw_unstable_value(device, byte_index, choices, &value);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    *observed_out = value == 0U ? (uint8_t)(stored_byte & (uint8_t)~unstable_mask)
                                : (uint8_t)(stored_byte | unstable_mask);
    return FSIM_STATUS_OK;
}

/* Resolves and observes each byte in increasing address order. Each deferred byte draws its state
 * before its value. */
static enum fsim_status fsim_observe_range(struct fsim_device *device, size_t address_bytes,
                                           size_t length_bytes, struct choice_driver *choices,
                                           uint8_t *observed)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        const size_t byte_index = address_bytes + index;
        enum fsim_status status = fsim_resolve_deferred_range(device, byte_index, 1U, choices);
        if (status == FSIM_STATUS_OK) {
            status = fsim_observe_byte(device, byte_index, choices, &observed[index]);
        }
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
    return FSIM_STATUS_OK;
}

bool fsim_mask_range_is_zero(const uint8_t *masks, size_t length_bytes)
{
    size_t index = 0U;
    for (; length_bytes - index >= sizeof(uint64_t); index += sizeof(uint64_t)) {
        uint64_t word = 0U;
        memcpy(&word, &masks[index], sizeof(word));
        if (word != 0U) {
            return false;
        }
    }
    for (; index < length_bytes; ++index) {
        if (masks[index] != 0U) {
            return false;
        }
    }
    return true;
}

enum fsim_status fsim_materialize_resolving_read(struct fsim_device *device, size_t address_bytes,
                                                 uint8_t *buffer, size_t length_bytes,
                                                 struct choice_driver *choices)
{
    if (fsim_mask_range_is_zero(&device->unstable_masks[address_bytes], length_bytes) &&
        fsim_mask_range_is_zero(&device->deferred_masks[address_bytes], length_bytes)) {
        memcpy(buffer, &device->storage[address_bytes], length_bytes);
        return FSIM_STATUS_OK;
    }

    uint8_t *observed = malloc(length_bytes);
    if (observed == NULL) {
        return FSIM_STATUS_NO_MEMORY;
    }

    struct fsim_snapshot snapshot = {0};
    enum fsim_status status = fsim_snapshot_take(device, address_bytes, length_bytes, &snapshot);
    if (status != FSIM_STATUS_OK) {
        free(observed);
        return status;
    }

    status = fsim_observe_range(device, address_bytes, length_bytes, choices, observed);
    if (status == FSIM_STATUS_OK) {
        memcpy(buffer, observed, length_bytes);
    } else {
        fsim_snapshot_restore(device, &snapshot);
    }
    fsim_snapshot_free(&snapshot);
    free(observed);
    return status;
}
