#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

enum fsim_status fsim_device_resolve_at_first_read(struct fsim_device *device,
                                                   uint32_t max_value_changes)
{
    if (device == NULL || device->stats.operation_count != 0U) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    device->resolve_at_first_read = true;
    device->max_value_changes = max_value_changes;
    device->value_change_count = 0U;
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
    snapshot->stored_bytes = NULL;
    snapshot->unstable_masks = NULL;
    snapshot->deferred_masks = NULL;
    snapshot->last_read_values = NULL;
}

enum fsim_status fsim_snapshot_take(const struct fsim_device *device, size_t address_bytes,
                                    size_t length_bytes, struct fsim_snapshot *snapshot_out)
{
    snapshot_out->address_bytes = address_bytes;
    snapshot_out->length_bytes = length_bytes;
    snapshot_out->value_change_count = device->value_change_count;
    snapshot_out->stored_bytes =
        fsim_duplicate_range(&device->storage[address_bytes], length_bytes);
    snapshot_out->unstable_masks =
        fsim_duplicate_range(&device->unstable_masks[address_bytes], length_bytes);
    snapshot_out->deferred_masks =
        fsim_duplicate_range(&device->deferred_masks[address_bytes], length_bytes);
    snapshot_out->last_read_values =
        fsim_duplicate_range(&device->last_read_values[address_bytes], length_bytes);
    if (snapshot_out->stored_bytes == NULL || snapshot_out->unstable_masks == NULL ||
        snapshot_out->deferred_masks == NULL || snapshot_out->last_read_values == NULL) {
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
    device->value_change_count = snapshot->value_change_count;
}

void fsim_clear_resolution_range(struct fsim_device *device, size_t address_bytes,
                                 size_t length_bytes)
{
    memset(&device->deferred_masks[address_bytes], 0, length_bytes);
    memset(&device->last_read_values[address_bytes], 0, length_bytes);
}

/* Resolves the deferred bits of one byte with one state draw: unchanged keeps them at one,
 * programmed clears them to zero, and unstable marks them for the reads of the byte. */
static enum fsim_status fsim_resolve_deferred_byte(struct fsim_device *device, size_t byte_index,
                                                   struct choice_driver *choices)
{
    uint32_t selected_state = 0U;
    const enum fsim_status status =
        fsim_pick_value(choices, FSIM_PROGRAM_BIT_STATE_COUNT, &selected_state);
    if (status != FSIM_STATUS_OK) {
        return status;
    }

    const uint8_t deferred_mask = device->deferred_masks[byte_index];
    device->deferred_masks[byte_index] = 0U;
    if (selected_state == FSIM_PROGRAM_BIT_PROGRAMMED) {
        device->storage[byte_index] &= (uint8_t)~deferred_mask;
    } else if (selected_state == FSIM_PROGRAM_BIT_UNSTABLE) {
        device->unstable_masks[byte_index] |= deferred_mask;
    }
    return FSIM_STATUS_OK;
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

/* Draws the value that a read of an unstable byte observes. Once the change count reaches its
 * bound, a byte with a last value keeps that value without a draw. */
static enum fsim_status fsim_draw_unstable_value(struct fsim_device *device, size_t byte_index,
                                                 struct choice_driver *choices, uint32_t *value_out)
{
    const bool has_last_value = device->last_read_values[byte_index] != FSIM_LAST_READ_NONE;
    if (has_last_value && device->value_change_count == device->max_value_changes) {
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

enum fsim_status fsim_materialize_resolving_read(struct fsim_device *device, size_t address_bytes,
                                                 uint8_t *buffer, size_t length_bytes,
                                                 struct choice_driver *choices)
{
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
