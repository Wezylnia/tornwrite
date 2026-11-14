#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

/* The copied state. The arrays have the sizes of the device the copy was taken from, and the
 * geometry is recorded, so that a copy restores only into a device of the same geometry. */
struct fsim_device_state {
    size_t size_bytes;
    size_t sector_count;
    uint8_t *storage;
    uint8_t *unstable_masks;
    uint8_t *deferred_masks;
    uint8_t *last_read_values;
    uint8_t *erase_bases;
    uint8_t *read_holds;
    uint8_t *weak_sectors;
    uint64_t *erase_counts;
    struct fsim_stats stats;
    uint32_t value_change_count;
    uint32_t mixed_byte_count;
    uint32_t erase_deviation_count;
    enum fsim_status last_operation_status;
};

/* Allocates a copy of `length` bytes of `source` at `*copy_out`. Returns NO_MEMORY, and leaves
 * `*copy_out` NULL, when the allocation fails. */
static enum fsim_status copy_bytes(uint8_t **copy_out, const uint8_t *source, size_t length)
{
    *copy_out = malloc(length);
    if (*copy_out == NULL) {
        return FSIM_STATUS_NO_MEMORY;
    }
    memcpy(*copy_out, source, length);
    return FSIM_STATUS_OK;
}

/* Copies the per-byte and per-sector arrays of `device` into `state`. The caller frees `state`
 * when this returns an error. */
static enum fsim_status copy_arrays(const struct fsim_device *device,
                                    struct fsim_device_state *state)
{
    const size_t erase_count_bytes = state->sector_count * sizeof(*state->erase_counts);
    enum fsim_status status = copy_bytes(&state->storage, device->storage, state->size_bytes);
    if (status == FSIM_STATUS_OK) {
        status = copy_bytes(&state->unstable_masks, device->unstable_masks, state->size_bytes);
    }
    if (status == FSIM_STATUS_OK) {
        status = copy_bytes(&state->deferred_masks, device->deferred_masks, state->size_bytes);
    }
    if (status == FSIM_STATUS_OK) {
        status = copy_bytes(&state->last_read_values, device->last_read_values, state->size_bytes);
    }
    if (status == FSIM_STATUS_OK) {
        status = copy_bytes(&state->erase_bases, device->erase_bases, state->size_bytes);
    }
    if (status == FSIM_STATUS_OK) {
        status = copy_bytes(&state->read_holds, device->read_holds, state->size_bytes);
    }
    if (status == FSIM_STATUS_OK) {
        status = copy_bytes(&state->weak_sectors, device->weak_sectors, state->sector_count);
    }
    if (status == FSIM_STATUS_OK) {
        state->erase_counts = malloc(erase_count_bytes);
        status = state->erase_counts == NULL ? FSIM_STATUS_NO_MEMORY : FSIM_STATUS_OK;
    }
    if (status == FSIM_STATUS_OK) {
        memcpy(state->erase_counts, device->erase_counts, erase_count_bytes);
    }
    return status;
}

enum fsim_status fsim_device_state_take(const struct fsim_device *device,
                                        struct fsim_device_state **state_out)
{
    if (device == NULL || state_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    struct fsim_device_state *state = calloc(1U, sizeof(*state));
    if (state == NULL) {
        return FSIM_STATUS_NO_MEMORY;
    }
    state->size_bytes = device->size_bytes;
    state->sector_count = device->geometry.sector_count;
    state->stats = device->stats;
    state->value_change_count = device->value_change_count;
    state->mixed_byte_count = device->mixed_byte_count;
    state->erase_deviation_count = device->erase_deviation_count;
    state->last_operation_status = device->last_operation_status;
    const enum fsim_status status = copy_arrays(device, state);
    if (status != FSIM_STATUS_OK) {
        fsim_device_state_free(state);
        return status;
    }
    *state_out = state;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_state_restore(struct fsim_device *device,
                                           const struct fsim_device_state *state)
{
    if (device == NULL || state == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->size_bytes != state->size_bytes ||
        device->geometry.sector_count != state->sector_count) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    memcpy(device->storage, state->storage, state->size_bytes);
    memcpy(device->unstable_masks, state->unstable_masks, state->size_bytes);
    memcpy(device->deferred_masks, state->deferred_masks, state->size_bytes);
    memcpy(device->last_read_values, state->last_read_values, state->size_bytes);
    memcpy(device->erase_bases, state->erase_bases, state->size_bytes);
    memcpy(device->read_holds, state->read_holds, state->size_bytes);
    memcpy(device->weak_sectors, state->weak_sectors, state->sector_count);
    memcpy(device->erase_counts, state->erase_counts,
           state->sector_count * sizeof(*state->erase_counts));
    device->stats = state->stats;
    device->value_change_count = state->value_change_count;
    device->mixed_byte_count = state->mixed_byte_count;
    device->erase_deviation_count = state->erase_deviation_count;
    device->last_operation_status = state->last_operation_status;
    return FSIM_STATUS_OK;
}

void fsim_device_state_free(struct fsim_device_state *state)
{
    if (state == NULL) {
        return;
    }
    free(state->storage);
    free(state->unstable_masks);
    free(state->deferred_masks);
    free(state->last_read_values);
    free(state->erase_bases);
    free(state->read_holds);
    free(state->weak_sectors);
    free(state->erase_counts);
    free(state);
}
