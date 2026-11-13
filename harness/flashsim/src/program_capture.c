#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

/* Allocates the copies of the state of `device` that `capture` keeps. Returns NO_MEMORY when an
 * allocation fails; the caller releases the capture, which frees the copies that exist. */
static enum fsim_status fsim_program_capture_allocate(const struct fsim_device *device,
                                                      struct fsim_program_capture *capture)
{
    capture->storage = malloc(device->size_bytes);
    capture->unstable_masks = malloc(device->size_bytes);
    capture->deferred_masks = malloc(device->size_bytes);
    capture->last_read_values = malloc(device->size_bytes);
    capture->erase_bases = malloc(device->size_bytes);
    capture->read_holds = malloc(device->size_bytes);
    capture->weak_sectors = malloc(device->geometry.sector_count);
    capture->erase_counts = malloc(device->geometry.sector_count * sizeof(*capture->erase_counts));
    if (capture->storage == NULL || capture->unstable_masks == NULL ||
        capture->deferred_masks == NULL || capture->last_read_values == NULL ||
        capture->erase_bases == NULL || capture->read_holds == NULL ||
        capture->weak_sectors == NULL || capture->erase_counts == NULL) {
        return FSIM_STATUS_NO_MEMORY;
    }
    return FSIM_STATUS_OK;
}

void fsim_program_capture_free(struct fsim_program_capture *capture)
{
    if (capture == NULL) {
        return;
    }
    free(capture->erase_counts);
    free(capture->weak_sectors);
    free(capture->last_read_values);
    free(capture->read_holds);
    free(capture->erase_bases);
    free(capture->deferred_masks);
    free(capture->unstable_masks);
    free(capture->storage);
    free(capture->request_bytes);
    free(capture);
}

enum fsim_status fsim_device_arm_program_capture(struct fsim_device *device,
                                                 uint64_t operation_index)
{
    if (device == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->interrupted) {
        return FSIM_STATUS_DEVICE_INTERRUPTED;
    }
    if (operation_index == 0U || operation_index <= device->stats.operation_count ||
        device->capture_armed || device->clean_cut_armed || device->torn_kind != FSIM_TORN_NONE) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->capture == NULL) {
        device->capture = calloc(1U, sizeof(*device->capture));
        if (device->capture == NULL) {
            return FSIM_STATUS_NO_MEMORY;
        }
        const enum fsim_status allocate_status =
            fsim_program_capture_allocate(device, device->capture);
        if (allocate_status != FSIM_STATUS_OK) {
            fsim_program_capture_free(device->capture);
            device->capture = NULL;
            return allocate_status;
        }
    }
    device->capture->operation_index = operation_index;
    device->capture->stored = false;
    device->capture_armed = true;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_program_capture_stored(const struct fsim_device *device,
                                                    bool *stored_out)
{
    if (device == NULL || stored_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    *stored_out = device->capture != NULL && device->capture->stored;
    return FSIM_STATUS_OK;
}

bool fsim_program_capture_is_due(const struct fsim_device *device)
{
    return device->capture_armed &&
           device->stats.operation_count + 1U == device->capture->operation_index;
}

enum fsim_status fsim_program_capture_store(struct fsim_device *device, size_t address_bytes,
                                            const uint8_t *buffer, size_t length_bytes)
{
    struct fsim_program_capture *capture = device->capture;
    uint8_t *request_bytes = malloc(length_bytes);
    if (request_bytes == NULL) {
        return FSIM_STATUS_NO_MEMORY;
    }
    memcpy(request_bytes, buffer, length_bytes);
    free(capture->request_bytes);
    capture->request_bytes = request_bytes;
    capture->address_bytes = address_bytes;
    capture->length_bytes = length_bytes;

    memcpy(capture->storage, device->storage, device->size_bytes);
    memcpy(capture->unstable_masks, device->unstable_masks, device->size_bytes);
    memcpy(capture->deferred_masks, device->deferred_masks, device->size_bytes);
    memcpy(capture->last_read_values, device->last_read_values, device->size_bytes);
    memcpy(capture->erase_bases, device->erase_bases, device->size_bytes);
    memcpy(capture->read_holds, device->read_holds, device->size_bytes);
    memcpy(capture->weak_sectors, device->weak_sectors, device->geometry.sector_count);
    memcpy(capture->erase_counts, device->erase_counts,
           device->geometry.sector_count * sizeof(*capture->erase_counts));
    capture->stats = device->stats;
    capture->value_change_count = device->value_change_count;
    capture->mixed_byte_count = device->mixed_byte_count;
    capture->erase_deviation_count = device->erase_deviation_count;
    capture->last_operation_status = device->last_operation_status;

    capture->stored = true;
    device->capture_armed = false;
    device->interrupted = true;
    return FSIM_STATUS_POWER_CUT;
}

enum fsim_status fsim_device_restore_program_capture(struct fsim_device *device)
{
    if (device == NULL || device->capture == NULL || !device->capture->stored) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    const struct fsim_program_capture *capture = device->capture;
    memcpy(device->storage, capture->storage, device->size_bytes);
    memcpy(device->unstable_masks, capture->unstable_masks, device->size_bytes);
    memcpy(device->deferred_masks, capture->deferred_masks, device->size_bytes);
    memcpy(device->last_read_values, capture->last_read_values, device->size_bytes);
    memcpy(device->erase_bases, capture->erase_bases, device->size_bytes);
    memcpy(device->read_holds, capture->read_holds, device->size_bytes);
    memcpy(device->weak_sectors, capture->weak_sectors, device->geometry.sector_count);
    memcpy(device->erase_counts, capture->erase_counts,
           device->geometry.sector_count * sizeof(*device->erase_counts));
    device->stats = capture->stats;
    device->value_change_count = capture->value_change_count;
    device->mixed_byte_count = capture->mixed_byte_count;
    device->erase_deviation_count = capture->erase_deviation_count;
    device->last_operation_status = capture->last_operation_status;

    device->interrupted = false;
    device->clean_cut_armed = false;
    device->clean_cut_operation_index = 0U;
    device->clean_cut_phase = FSIM_CUT_PHASE_INVALID;
    fsim_clear_torn_fault(device);
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_replay_program_capture(struct fsim_device *device,
                                                    struct choice_driver *torn_choices)
{
    if (device == NULL || torn_choices == NULL || device->capture == NULL ||
        !device->capture->stored) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    const struct fsim_program_capture *capture = device->capture;
    const enum fsim_status arm_status =
        fsim_device_arm_torn_program(device, capture->operation_index, torn_choices);
    if (arm_status != FSIM_STATUS_OK) {
        return arm_status;
    }
    return fsim_program_with_driver(device, capture->address_bytes, capture->request_bytes,
                                    capture->length_bytes, device->choices);
}
