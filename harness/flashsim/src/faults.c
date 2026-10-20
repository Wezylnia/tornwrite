#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

void fsim_clear_torn_fault(struct fsim_device *device)
{
    device->torn_kind = FSIM_TORN_NONE;
    device->torn_operation_index = 0U;
    device->torn_sector_index = 0U;
    device->torn_choices = NULL;
}

FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_arm_clean_cut(struct fsim_device *device,
                                                                   uint64_t cut_operation_index,
                                                                   struct choice_driver *choices)
{
    if (device == NULL || choices == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->interrupted) {
        return FSIM_STATUS_DEVICE_INTERRUPTED;
    }
    if (cut_operation_index == 0U || cut_operation_index <= device->stats.operation_count ||
        device->clean_cut_armed || device->torn_kind != FSIM_TORN_NONE) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    uint32_t selected_phase = 0U;
    const enum choice_status choice_status =
        choice_pick(choices, FSIM_CUT_PHASE_COUNT, &selected_phase);
    if (choice_status == CHOICE_STATUS_NO_MEMORY) {
        return FSIM_STATUS_NO_MEMORY;
    }
    if (choice_status == CHOICE_STATUS_COUNTER_OVERFLOW) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }
    if (choice_status != CHOICE_STATUS_OK) {
        return FSIM_STATUS_CHOICE_ERROR;
    }

    device->clean_cut_operation_index = cut_operation_index;
    device->clean_cut_phase = selected_phase == 0U ? FSIM_CUT_PHASE_BEFORE : FSIM_CUT_PHASE_AFTER;
    device->clean_cut_armed = true;
    return FSIM_STATUS_OK;
}

FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_arm_torn_program(struct fsim_device *device,
                                                                      uint64_t operation_index,
                                                                      struct choice_driver *choices)
{
    if (device == NULL || choices == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->interrupted) {
        return FSIM_STATUS_DEVICE_INTERRUPTED;
    }
    if (!fsim_profile_is_generic_nor(&device->profile)) {
        return FSIM_STATUS_UNSUPPORTED_PROFILE;
    }
    if (operation_index == 0U || operation_index <= device->stats.operation_count ||
        device->clean_cut_armed || device->torn_kind != FSIM_TORN_NONE) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    device->torn_kind = FSIM_TORN_PROGRAM;
    device->torn_operation_index = operation_index;
    device->torn_choices = choices;
    return FSIM_STATUS_OK;
}

FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_arm_torn_erase(struct fsim_device *device,
                                                                    uint64_t operation_index,
                                                                    size_t sector_index,
                                                                    struct choice_driver *choices)
{
    if (device == NULL || choices == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    if (device->interrupted) {
        return FSIM_STATUS_DEVICE_INTERRUPTED;
    }
    if (!fsim_profile_is_generic_nor(&device->profile)) {
        return FSIM_STATUS_UNSUPPORTED_PROFILE;
    }
    if (operation_index == 0U || operation_index <= device->stats.operation_count ||
        sector_index >= device->geometry.sector_count || device->clean_cut_armed ||
        device->torn_kind != FSIM_TORN_NONE) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    device->torn_kind = FSIM_TORN_ERASE;
    device->torn_operation_index = operation_index;
    device->torn_sector_index = sector_index;
    device->torn_choices = choices;
    return FSIM_STATUS_OK;
}

FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_reopen(struct fsim_device *device)
{
    if (device == NULL || !device->interrupted) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    device->interrupted = false;
    device->clean_cut_armed = false;
    device->clean_cut_operation_index = 0U;
    device->clean_cut_phase = FSIM_CUT_PHASE_INVALID;
    fsim_clear_torn_fault(device);
    return FSIM_STATUS_OK;
}
