#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

bool fsim_sector_is_worn(const struct fsim_device *device, size_t sector_index)
{
    return device->profile.endurance_erases != 0U &&
           device->erase_counts[sector_index] >= device->profile.endurance_erases;
}

bool fsim_range_has_worn_sector(const struct fsim_device *device, size_t address_bytes,
                                size_t length_bytes)
{
    const size_t first_sector = address_bytes / device->geometry.sector_size_bytes;
    const size_t last_sector =
        (address_bytes + length_bytes - 1U) / device->geometry.sector_size_bytes;
    for (size_t sector = first_sector; sector <= last_sector; ++sector) {
        if (fsim_sector_is_worn(device, sector)) {
            return true;
        }
    }
    return false;
}

void fsim_mark_worn_sectors_weak(struct fsim_device *device, size_t address_bytes,
                                 size_t length_bytes)
{
    const size_t first_sector = address_bytes / device->geometry.sector_size_bytes;
    const size_t last_sector =
        (address_bytes + length_bytes - 1U) / device->geometry.sector_size_bytes;
    for (size_t sector = first_sector; sector <= last_sector; ++sector) {
        if (fsim_sector_is_worn(device, sector)) {
            device->weak_sectors[sector] = FSIM_WEAK_SECTOR_FLAG;
        }
    }
}

enum fsim_status fsim_select_access_mode(struct choice_driver *choices, bool torn_is_due,
                                         bool target_is_worn, enum fsim_access_mode *mode_out)
{
    *mode_out = FSIM_ACCESS_NORMAL;
    if (torn_is_due) {
        *mode_out = FSIM_ACCESS_TORN;
        return FSIM_STATUS_OK;
    }
    if (!target_is_worn) {
        return FSIM_STATUS_OK;
    }

    uint32_t outcome = 0U;
    const enum fsim_status status =
        fsim_pick_value(choices, FSIM_END_OF_LIFE_OUTCOME_COUNT, &outcome);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    if (outcome == FSIM_END_OF_LIFE_FAILED) {
        *mode_out = FSIM_ACCESS_FAILED;
    }
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_finish_access(struct fsim_device *device, enum fsim_access_mode mode,
                                    uint64_t next_time_ns, bool clean_cut_is_due)
{
    if (mode == FSIM_ACCESS_TORN) {
        return fsim_finish_torn_operation(device, next_time_ns);
    }
    const enum fsim_status status = fsim_finish_operation(device, next_time_ns, clean_cut_is_due);
    if (mode == FSIM_ACCESS_FAILED && status == FSIM_STATUS_OK) {
        return FSIM_STATUS_OPERATION_FAILED;
    }
    return status;
}
