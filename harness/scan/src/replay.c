#include <stdlib.h>

#include <scan/replay.h>

#include "scan_internal.h"

/* Reports whether the campaign of `config` records cases of `fault_model`. A retry campaign
 * records no weak-sector case. */
static bool scan_replay_supports(const struct scan_config *config,
                                 enum scan_fault_model fault_model)
{
    if (fault_model == SCAN_FAULT_WEAK_SECTOR) {
        return !config->retry_interrupted_update;
    }
    return fault_model == SCAN_FAULT_CLEAN_CUT || fault_model == SCAN_FAULT_TORN_PROGRAM ||
           fault_model == SCAN_FAULT_TORN_ERASE;
}

/* Returns the entry of `trace` for the absolute operation `operation_index`, or NULL when the
 * update has no such operation. */
static const struct scan_update_operation *
scan_trace_operation(const struct scan_update_trace *trace, uint64_t operation_index)
{
    const uint64_t base = trace->base_operation_count;
    if (operation_index <= base || operation_index - base > trace->count) {
        return NULL;
    }
    return &trace->operations[(size_t)(operation_index - base - 1U)];
}

/* Finds the sector that the update erases at the absolute operation `cut_operation_index`, from the
 * measured update as the campaign does. Returns INVALID_ARGUMENT when that operation of the update
 * is not an erase. */
static enum scan_status scan_find_erased_sector(const struct scan_campaign *campaign, uint64_t seed,
                                                uint64_t cut_operation_index, size_t *sector_out)
{
    struct scan_update_trace trace = {
        .operations = NULL, .count = 0U, .capacity = 0U, .growth_failed = false};
    enum scan_status status = scan_measure_update(campaign, seed, &trace);
    if (status == SCAN_STATUS_OK) {
        const struct scan_update_operation *operation =
            scan_trace_operation(&trace, cut_operation_index);
        if (operation != NULL && operation->kind == FSIM_TRACE_OPERATION_ERASE) {
            *sector_out = scan_operation_sector(campaign, operation);
        } else {
            status = SCAN_STATUS_INVALID_ARGUMENT;
        }
    }
    free(trace.operations);
    return status;
}

/* Arms the cut for the replayed fault. The index is absolute, as in a scan record. */
static enum scan_status scan_arm_replay_fault(struct scan_case *scan_case,
                                              enum scan_fault_model fault_model,
                                              uint64_t cut_operation_index, size_t sector,
                                              struct choice_driver *choices)
{
    enum fsim_status armed = FSIM_STATUS_INVALID_ARGUMENT;
    if (fault_model == SCAN_FAULT_CLEAN_CUT) {
        armed = fsim_device_arm_clean_cut(scan_case->device, cut_operation_index, choices);
    } else if (fault_model == SCAN_FAULT_TORN_PROGRAM) {
        armed = fsim_device_arm_torn_program(scan_case->device, cut_operation_index, choices);
    } else {
        armed = fsim_device_arm_torn_erase(scan_case->device, cut_operation_index, sector, choices);
    }
    if (armed == FSIM_STATUS_INVALID_ARGUMENT) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    return armed == FSIM_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

/* Returns true when `range` names a non-empty byte range with a buffer, inside the device of
 * `config`, for a fault that cuts an update. The device size is computed without overflow. */
static bool scan_replay_range_fits(const struct scan_config *config,
                                   enum scan_fault_model fault_model,
                                   const struct scan_replay_byte_range *range)
{
    const uint64_t sector_size = config->flash_geometry.sector_size_bytes;
    const uint64_t sector_count = config->flash_geometry.sector_count;
    if (fault_model == SCAN_FAULT_WEAK_SECTOR || range->bytes_out == NULL ||
        range->length_bytes == 0U || sector_size == 0U || sector_count > UINT64_MAX / sector_size) {
        return false;
    }
    const uint64_t device_bytes = sector_size * sector_count;
    return range->address_bytes < device_bytes &&
           range->length_bytes <= device_bytes - range->address_bytes;
}

/* Copies the stored value of each byte of `range` from the device of `scan_case`. The device is
 * only queried, so the state that recovery finds is the state that the cut left. */
static enum scan_status scan_capture_byte_range(const struct scan_case *scan_case,
                                                struct scan_replay_byte_range *range)
{
    for (uint64_t offset = 0U; offset < range->length_bytes; ++offset) {
        struct fsim_byte_state state = {0};
        if (fsim_device_get_byte_state(scan_case->device, (size_t)(range->address_bytes + offset),
                                       &state) != FSIM_STATUS_OK) {
            return SCAN_STATUS_DEVICE_ERROR;
        }
        range->bytes_out[offset] = state.stored_value;
    }
    range->captured = true;
    return SCAN_STATUS_OK;
}

/* Replays a clean cut, a torn program or a torn erase. When `range` is not NULL, its bytes are read
 * after the update and before recovery. */
static enum scan_status scan_replay_cut(const struct scan_campaign *campaign, uint64_t seed,
                                        enum scan_fault_model fault_model,
                                        uint64_t cut_operation_index, struct choice_driver *driver,
                                        struct scan_replay_byte_range *range,
                                        struct scan_replay_result *result_out)
{
    size_t sector = 0U;
    enum scan_status status =
        fault_model == SCAN_FAULT_TORN_ERASE
            ? scan_find_erased_sector(campaign, seed, cut_operation_index, &sector)
            : SCAN_STATUS_OK;
    struct scan_case scan_case = {0};
    if (status == SCAN_STATUS_OK) {
        status = scan_case_create(campaign, seed, driver, &scan_case);
    }
    if (status == SCAN_STATUS_OK) {
        status =
            scan_arm_replay_fault(&scan_case, fault_model, cut_operation_index, sector, driver);
    }
    if (status == SCAN_STATUS_OK) {
        struct scan_fault_outcome outcome = {false, NULL, NULL};
        status = scan_apply_update(&scan_case);
        if (status == SCAN_STATUS_OK && range != NULL) {
            status = scan_capture_byte_range(&scan_case, range);
        }
        if (status == SCAN_STATUS_OK) {
            status = scan_evaluate_applied_fault(&scan_case, driver, cut_operation_index, &outcome);
        }
        if (status == SCAN_STATUS_OK) {
            result_out->cut_triggered = outcome.triggered;
            result_out->violation_rule = outcome.rule;
            result_out->details = outcome.details;
        }
    }
    scan_case_destroy(&scan_case);
    return status;
}

/* Replays a weak-sector case whose update starts at the absolute operation `write_index`. */
static enum scan_status scan_replay_weak_sector(const struct scan_campaign *campaign, uint64_t seed,
                                                uint64_t write_index, struct choice_driver *driver,
                                                struct scan_replay_result *result_out)
{
    struct scan_case scan_case = {0};
    uint64_t next_index = 0U;
    bool mounted = false;
    enum scan_status status = scan_weak_case_prepare(campaign, seed, driver, &scan_case, &mounted);
    if (status == SCAN_STATUS_OK) {
        status = scan_next_operation_index(&scan_case, &next_index);
    }
    if (status == SCAN_STATUS_OK && next_index != write_index) {
        status = SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_weak_case_check(&scan_case, driver, mounted, &result_out->violation_rule,
                                      &result_out->details);
    }
    scan_case_destroy(&scan_case);
    return status;
}

SCAN_WARN_UNUSED_RESULT enum scan_status
scan_replay_case(const struct scan_target *target, const struct scan_config *config,
                 enum scan_fault_model fault_model, uint64_t cut_operation_index,
                 const uint32_t *choices, size_t choice_count,
                 struct scan_replay_result *result_out)
{
    return scan_replay_case_with_range(target, config, fault_model, cut_operation_index, choices,
                                       choice_count, NULL, result_out);
}

SCAN_WARN_UNUSED_RESULT enum scan_status
scan_replay_case_with_range(const struct scan_target *target, const struct scan_config *config,
                            enum scan_fault_model fault_model, uint64_t cut_operation_index,
                            const uint32_t *choices, size_t choice_count,
                            struct scan_replay_byte_range *range,
                            struct scan_replay_result *result_out)
{
    if (target == NULL || config == NULL || result_out == NULL || cut_operation_index == 0U ||
        (choice_count > 0U && choices == NULL)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (!scan_replay_supports(config, fault_model) ||
        !target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (range != NULL && !scan_replay_range_fits(config, fault_model, range)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_replay_result){0};
    struct scan_preload_plan plan = {false, 0U};
    const enum scan_status plan_status = scan_plan_preload(target, config, &plan);
    if (plan_status != SCAN_STATUS_OK) {
        return plan_status;
    }
    if (!plan.reached) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct choice_driver *driver = NULL;
    if (choice_create_replay(choices, choice_count, &driver) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    const struct scan_campaign campaign = {
        .target = target,
        .geometry = config->flash_geometry,
        .erase_starts_with_pre_program = config->erase_starts_with_pre_program,
        .retry_interrupted_update = config->retry_interrupted_update,
        .filler_put_count = plan.filler_put_count,
        .preload_before_update = config->preload_before_update,
        .resident_keys = config->resident_keys,
    };
    const enum scan_status status =
        fault_model == SCAN_FAULT_WEAK_SECTOR
            ? scan_replay_weak_sector(&campaign, config->workload_seed, cut_operation_index, driver,
                                      result_out)
            : scan_replay_cut(&campaign, config->workload_seed, fault_model, cut_operation_index,
                              driver, range, result_out);
    result_out->choices_exhausted = choice_replay_exhausted(driver);
    result_out->choice_rejected = choice_replay_rejected(driver);
    choice_driver_destroy(driver);
    return status;
}

SCAN_WARN_UNUSED_RESULT enum scan_status
scan_torn_program_offset(const struct scan_campaign *campaign, uint64_t seed,
                         uint64_t cut_operation_index, uint64_t *offset_out)
{
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    enum scan_status status = scan_measure_update(campaign, seed, &trace);
    if (status == SCAN_STATUS_OK) {
        const struct scan_update_operation *operation =
            scan_trace_operation(&trace, cut_operation_index);
        if (operation != NULL && operation->kind == FSIM_TRACE_OPERATION_PROGRAM) {
            *offset_out = cut_operation_index - trace.base_operation_count;
        } else {
            status = SCAN_STATUS_INVALID_ARGUMENT;
        }
    }
    free(trace.operations);
    return status;
}

SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_torn_program_at(const struct scan_campaign *campaign, uint64_t seed,
                         uint64_t cut_operation_index, bool program_settles_unstable_bits,
                         struct choice_driver *choices, struct scan_replay_result *result_out)
{
    struct scan_case scan_case = {0};
    scan_case.program_settles_unstable_bits = program_settles_unstable_bits;
    enum scan_status status = scan_case_create(campaign, seed, choices, &scan_case);
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_torn_program(scan_case.device, cut_operation_index, choices) !=
            FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        struct scan_fault_outcome outcome = {false, NULL, NULL};
        status = scan_evaluate_fault(&scan_case, choices, cut_operation_index, &outcome);
        if (status == SCAN_STATUS_OK) {
            result_out->cut_triggered = outcome.triggered;
            result_out->violation_rule = outcome.rule;
            result_out->details = outcome.details;
        }
    }
    scan_case_destroy(&scan_case);
    result_out->choices_exhausted = choice_replay_exhausted(choices);
    result_out->choice_rejected = choice_replay_rejected(choices);
    return status;
}

SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_torn_program_case(const struct scan_target *target, const struct scan_config *config,
                           uint64_t cut_operation_index, struct choice_driver *choices,
                           struct scan_replay_result *result_out)
{
    if (target == NULL || config == NULL || choices == NULL || result_out == NULL ||
        cut_operation_index == 0U || !target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_replay_result){0};
    struct scan_preload_plan plan = {false, 0U};
    enum scan_status status = scan_plan_preload(target, config, &plan);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (!plan.reached) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const struct scan_campaign campaign = {
        .target = target,
        .geometry = config->flash_geometry,
        .erase_starts_with_pre_program = config->erase_starts_with_pre_program,
        .retry_interrupted_update = config->retry_interrupted_update,
        .filler_put_count = plan.filler_put_count,
        .preload_before_update = config->preload_before_update,
        .resident_keys = config->resident_keys,
    };
    uint64_t offset = 0U;
    status =
        scan_torn_program_offset(&campaign, config->workload_seed, cut_operation_index, &offset);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    return scan_run_torn_program_at(&campaign, config->workload_seed, cut_operation_index,
                                    config->program_settles_unstable_bits, choices, result_out);
}
