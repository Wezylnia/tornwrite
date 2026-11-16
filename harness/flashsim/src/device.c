#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

void fsim_generic_nor_program(uint8_t *stored_bytes, const uint8_t *requested_bytes,
                              size_t length_bytes, void *context)
{
    (void)context;

    for (size_t index = 0U; index < length_bytes; ++index) {
        stored_bytes[index] &= requested_bytes[index];
    }
}

void fsim_generic_nor_erase(uint8_t *sector_bytes, size_t sector_size_bytes, void *context)
{
    (void)context;
    memset(sector_bytes, (int)FSIM_GENERIC_NOR_ERASED_VALUE, sector_size_bytes);
}

const struct fsim_profile fsim_profile_generic_nor = {
    .erased_value = FSIM_GENERIC_NOR_ERASED_VALUE,
    .program_bytes = fsim_generic_nor_program,
    .erase_bytes = fsim_generic_nor_erase,
    .context = NULL,
};

const struct fsim_profile fsim_profile_pre_programming_nor = {
    .erased_value = FSIM_GENERIC_NOR_ERASED_VALUE,
    .program_bytes = fsim_generic_nor_program,
    .erase_bytes = fsim_generic_nor_erase,
    .context = NULL,
    .erase_starts_with_pre_program = true,
};

/* Returns true when the program page of `profile` fits `geometry`: no page, or a page that is a
 * multiple of the program unit and divides the sector, so that no page crosses a sector. The
 * program unit and the sector size are not zero. */
static bool fsim_program_page_fits(const struct fsim_geometry *geometry,
                                   const struct fsim_profile *profile)
{
    const size_t page_bytes = profile->program_page_bytes;

    return page_bytes == 0U || (page_bytes % geometry->program_unit_bytes == 0U &&
                                geometry->sector_size_bytes % page_bytes == 0U);
}

enum fsim_status fsim_device_create(const struct fsim_geometry *geometry,
                                    const struct fsim_profile *profile,
                                    struct fsim_device **device_out)
{
    if (device_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    *device_out = NULL;
    if (geometry == NULL || profile == NULL || profile->program_bytes == NULL ||
        profile->erase_bytes == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    if (geometry->sector_size_bytes == 0U || geometry->sector_count == 0U ||
        geometry->read_unit_bytes == 0U || geometry->program_unit_bytes == 0U ||
        geometry->sector_size_bytes % geometry->read_unit_bytes != 0U ||
        geometry->sector_size_bytes % geometry->program_unit_bytes != 0U ||
        geometry->sector_count > SIZE_MAX / geometry->sector_size_bytes ||
        geometry->sector_count > SIZE_MAX / sizeof(uint64_t) ||
        !fsim_program_page_fits(geometry, profile)) {
        return FSIM_STATUS_INVALID_GEOMETRY;
    }

    struct fsim_device *device = calloc(1U, sizeof(*device));
    if (device == NULL) {
        return FSIM_STATUS_NO_MEMORY;
    }

    device->geometry = *geometry;
    device->profile = *profile;
    device->size_bytes = geometry->sector_size_bytes * geometry->sector_count;
    device->storage = malloc(device->size_bytes);
    device->unstable_masks = calloc(device->size_bytes, sizeof(*device->unstable_masks));
    device->erase_counts = calloc(geometry->sector_count, sizeof(*device->erase_counts));
    device->weak_sectors = calloc(geometry->sector_count, sizeof(*device->weak_sectors));
    device->deferred_masks = calloc(device->size_bytes, sizeof(*device->deferred_masks));
    device->erase_bases = calloc(device->size_bytes, sizeof(*device->erase_bases));
    device->read_holds = calloc(device->size_bytes, sizeof(*device->read_holds));
    device->last_read_values = calloc(device->size_bytes, sizeof(*device->last_read_values));
    if (device->storage == NULL || device->unstable_masks == NULL || device->erase_counts == NULL ||
        device->weak_sectors == NULL || device->deferred_masks == NULL ||
        device->erase_bases == NULL || device->read_holds == NULL ||
        device->last_read_values == NULL) {
        fsim_device_destroy(device);
        return FSIM_STATUS_NO_MEMORY;
    }

    memset(device->storage, profile->erased_value, device->size_bytes);
    *device_out = device;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_get_geometry(const struct fsim_device *device,
                                          struct fsim_geometry *geometry_out)
{
    if (device == NULL || geometry_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    *geometry_out = device->geometry;
    return FSIM_STATUS_OK;
}

size_t fsim_device_get_program_page_bytes(const struct fsim_device *device)
{
    return device == NULL ? 0U : device->profile.program_page_bytes;
}

enum fsim_status fsim_device_is_interrupted(const struct fsim_device *device, bool *interrupted_out)
{
    if (device == NULL || interrupted_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    *interrupted_out = device->interrupted;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_get_last_operation_status(const struct fsim_device *device,
                                                       enum fsim_status *status_out)
{
    if (device == NULL || status_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    *status_out = device->last_operation_status;
    return FSIM_STATUS_OK;
}

void fsim_device_destroy(struct fsim_device *device)
{
    if (device == NULL) {
        return;
    }

    fsim_program_capture_free(device->capture);
    free(device->erase_counts);
    free(device->weak_sectors);
    free(device->last_read_values);
    free(device->read_holds);
    free(device->erase_bases);
    free(device->deferred_masks);
    free(device->unstable_masks);
    free(device->storage);
    free(device);
}

enum fsim_status fsim_get_erase_count(const struct fsim_device *device, size_t sector_index,
                                      uint64_t *erase_count_out)
{
    if (device == NULL || erase_count_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    if (sector_index >= device->geometry.sector_count) {
        return FSIM_STATUS_OUT_OF_RANGE;
    }

    *erase_count_out = device->erase_counts[sector_index];
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_set_choice_driver(struct fsim_device *device,
                                               struct choice_driver *choices)
{
    if (device == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    device->choices = choices;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_set_operation_observer(struct fsim_device *device,
                                                    fsim_operation_observer observer, void *context)
{
    if (device == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    device->operation_observer = observer;
    device->operation_observer_context = context;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_get_operation_observer(const struct fsim_device *device,
                                                    fsim_operation_observer *observer_out,
                                                    void **context_out)
{
    if (device == NULL || observer_out == NULL || context_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    *observer_out = device->operation_observer;
    *context_out = device->operation_observer_context;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_set_timing(struct fsim_device *device,
                                        const struct fsim_timing *timing)
{
    if (device == NULL || timing == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    device->timing = *timing;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_get_stats(const struct fsim_device *device,
                                       struct fsim_stats *stats_out)
{
    if (device == NULL || stats_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    *stats_out = device->stats;
    return FSIM_STATUS_OK;
}

bool fsim_profile_is_generic_nor(const struct fsim_profile *profile)
{
    return profile->erased_value == FSIM_GENERIC_NOR_ERASED_VALUE &&
           profile->program_bytes == fsim_generic_nor_program &&
           profile->erase_bytes == fsim_generic_nor_erase && profile->context == NULL;
}
