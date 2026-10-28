#include <stdlib.h>

#include <scan/deferred_case.h>

#include "scan_internal.h"

/* Checks the arguments that the deferred functions share, and fills `campaign_out` with the target,
 * the flash geometry and the filler puts of `plan`, for the configuration `config`. */
static enum scan_status scan_deferred_campaign(const struct scan_target *target,
                                               const struct scan_config *config,
                                               const struct scan_preload_plan *plan,
                                               struct scan_campaign *campaign_out)
{
    if (target == NULL || config == NULL || plan == NULL || campaign_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (!target->supports_geometry(&config->flash_geometry) || !plan->reached) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    size_t sector_bit_count = 0U;
    if (scan_sector_bit_count(&config->flash_geometry, &sector_bit_count) != SCAN_STATUS_OK) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    campaign_out->target = target;
    campaign_out->geometry = config->flash_geometry;
    campaign_out->retry_interrupted_update = config->retry_interrupted_update;
    campaign_out->filler_put_count = plan->filler_put_count;
    campaign_out->preload_before_update = config->preload_before_update;
    return SCAN_STATUS_OK;
}

/* Returns the offset of `operation_index` in the update when it is a program operation, and 0
 * otherwise. The first operation of the update has offset 1. */
static uint64_t scan_program_offset(const struct scan_update_trace *trace, uint64_t operation_index)
{
    if (operation_index <= trace->base_operation_count) {
        return 0U;
    }
    const uint64_t offset = operation_index - trace->base_operation_count;
    if (offset > trace->count) {
        return 0U;
    }
    return trace->operations[offset - 1U].kind == FSIM_TRACE_OPERATION_PROGRAM ? offset : 0U;
}

/* Returns the number of program operations in `trace`. */
static size_t scan_count_programs(const struct scan_update_trace *trace)
{
    size_t program_count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == FSIM_TRACE_OPERATION_PROGRAM) {
            ++program_count;
        }
    }
    return program_count;
}

/* Writes the one-based index of each program operation of `trace` into `indices`, in order. */
static void scan_fill_program_targets(const struct scan_update_trace *trace, uint64_t *indices)
{
    size_t next = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == FSIM_TRACE_OPERATION_PROGRAM) {
            indices[next] = trace->base_operation_count + index + 1U;
            ++next;
        }
    }
}

enum scan_status scan_list_program_targets(const struct scan_target *target,
                                           const struct scan_config *config, uint64_t **indices_out,
                                           size_t *count_out)
{
    if (indices_out == NULL || count_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *indices_out = NULL;
    *count_out = 0U;
    struct scan_preload_plan plan = {false, 0U};
    const enum scan_status plan_status = scan_plan_preload(target, config, &plan);
    if (plan_status != SCAN_STATUS_OK) {
        return plan_status;
    }
    return scan_list_program_targets_planned(target, config, &plan, indices_out, count_out);
}

enum scan_status scan_list_program_targets_planned(const struct scan_target *target,
                                                   const struct scan_config *config,
                                                   const struct scan_preload_plan *plan,
                                                   uint64_t **indices_out, size_t *count_out)
{
    if (indices_out == NULL || count_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *indices_out = NULL;
    *count_out = 0U;
    struct scan_campaign campaign = {0};
    enum scan_status status = scan_deferred_campaign(target, config, plan, &campaign);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    status = scan_measure_update(&campaign, config->workload_seed, &trace);
    const size_t program_count = status == SCAN_STATUS_OK ? scan_count_programs(&trace) : 0U;
    if (status == SCAN_STATUS_OK && program_count > 0U) {
        uint64_t *indices = malloc(program_count * sizeof(*indices));
        if (indices == NULL) {
            status = SCAN_STATUS_NO_MEMORY;
        } else {
            scan_fill_program_targets(&trace, indices);
            *indices_out = indices;
        }
    }
    if (status == SCAN_STATUS_OK) {
        *count_out = program_count;
    }
    free(trace.operations);
    return status;
}

/* Returns the first choice that the torn driver recorded: the number of units that the interrupted
 * program completed. Returns 0 when the driver recorded no choice. */
static uint64_t scan_completed_units(const struct choice_driver *torn_choices)
{
    const uint32_t *values = NULL;
    size_t value_count = 0U;
    if (choice_get_recorded(torn_choices, &values, &value_count) != CHOICE_STATUS_OK ||
        value_count == 0U) {
        return 0U;
    }
    return values[0];
}

/* Stores in `*count_out` the flash operations that the device made after the checkpoint call.
 * Returns DEVICE_ERROR when the device statistics cannot be read. */
static enum scan_status scan_count_operations_after_checkpoint(const struct scan_case *scan_case,
                                                               uint64_t *count_out)
{
    struct fsim_stats stats = {0};
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK ||
        stats.operation_count < scan_case->operations_at_checkpoint) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *count_out = stats.operation_count - scan_case->operations_at_checkpoint;
    return SCAN_STATUS_OK;
}

/* Tells whether the run's own driver was to draw the completed units and recorded no choice. The
 * driver then ran out before the count or refused it, and the simulator made no cut: no choice
 * comes before the count. */
static bool scan_count_not_drawn(const struct choice_driver *choices,
                                 const struct choice_driver *torn_choices)
{
    const uint32_t *values = NULL;
    size_t value_count = 0U;
    return torn_choices == choices &&
           choice_get_recorded(choices, &values, &value_count) == CHOICE_STATUS_OK &&
           value_count == 0U;
}

/* Evaluates the armed torn program of a deferred run and fills the outcome fields of `result_out`.
 * A run that draws its completed units from `choices` and never drew them is refused with
 * INVALID_ARGUMENT, or reported as exhausted when the driver ran out. The operations after the
 * checkpoint are counted only when the run reached its checkpoint. */
static enum scan_status scan_evaluate_deferred_case(struct scan_case *scan_case,
                                                    struct choice_driver *choices,
                                                    const struct choice_driver *torn_choices,
                                                    uint64_t cut_operation_index,
                                                    struct scan_deferred_result *result_out)
{
    struct scan_fault_outcome outcome = {false, NULL, NULL};
    const enum scan_status status =
        scan_evaluate_fault(scan_case, choices, cut_operation_index, &outcome);
    if (scan_count_not_drawn(choices, torn_choices)) {
        if (!choice_replay_exhausted(choices)) {
            return SCAN_STATUS_INVALID_ARGUMENT;
        }
        result_out->choices_exhausted = true;
        return SCAN_STATUS_OK;
    }
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    result_out->stopped = scan_case->stopped;
    result_out->choices_exhausted = choice_replay_exhausted(choices);
    result_out->completed_unit_count = scan_completed_units(torn_choices);
    result_out->settled_byte_count = scan_case->settled_byte_count;
    if (!result_out->stopped && !result_out->choices_exhausted) {
        result_out->violation_rule = outcome.rule;
        result_out->details = outcome.details;
    }
    if (!scan_case->checkpoint_reached) {
        return SCAN_STATUS_OK;
    }
    return scan_count_operations_after_checkpoint(scan_case,
                                                  &result_out->operations_after_checkpoint);
}

enum scan_status scan_run_deferred_case(const struct scan_target *target,
                                        const struct scan_config *config,
                                        uint64_t cut_operation_index, uint32_t max_value_changes,
                                        struct choice_driver *choices,
                                        const struct scan_checkpoint *checkpoint,
                                        struct scan_deferred_result *result_out)
{
    if (result_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_deferred_result){0};
    struct scan_preload_plan plan = {false, 0U};
    const enum scan_status plan_status = scan_plan_preload(target, config, &plan);
    if (plan_status != SCAN_STATUS_OK) {
        return plan_status;
    }
    return scan_run_deferred_case_planned(target, config, &plan, cut_operation_index,
                                          max_value_changes, choices, checkpoint, result_out);
}

enum scan_status
scan_run_deferred_case_planned(const struct scan_target *target, const struct scan_config *config,
                               const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                               uint32_t max_value_changes, struct choice_driver *choices,
                               const struct scan_checkpoint *checkpoint,
                               struct scan_deferred_result *result_out)
{
    return scan_run_deferred_case_watched(target, config, plan, cut_operation_index,
                                          max_value_changes, choices, checkpoint, NULL, result_out);
}

enum scan_status scan_run_deferred_case_watched(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, uint64_t cut_operation_index, uint32_t max_value_changes,
    struct choice_driver *choices, const struct scan_checkpoint *checkpoint,
    const struct scan_operation_watch *watch, struct scan_deferred_result *result_out)
{
    if (result_out == NULL || choices == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_deferred_result){0};
    if (watch != NULL && watch->operation == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct scan_campaign campaign = {0};
    enum scan_status status = scan_deferred_campaign(target, config, plan, &campaign);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    status = scan_measure_update(&campaign, config->workload_seed, &trace);
    const uint64_t offset =
        status == SCAN_STATUS_OK ? scan_program_offset(&trace, cut_operation_index) : 0U;
    free(trace.operations);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (offset == 0U) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }

    struct choice_driver *seeded_choices = NULL;
    if (!config->choose_completed_units &&
        choice_create_random(config->workload_seed + offset, &seeded_choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    struct choice_driver *torn_choices = config->choose_completed_units ? choices : seeded_choices;
    struct scan_case scan_case = {0};
    scan_case.resolve_at_first_read = true;
    scan_case.max_value_changes = max_value_changes;
    scan_case.checkpoint = checkpoint;
    scan_case.watch = watch;
    status = scan_case_create(&campaign, config->workload_seed, choices, &scan_case);
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_torn_program(scan_case.device, cut_operation_index, torn_choices) !=
            FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_evaluate_deferred_case(&scan_case, choices, torn_choices, cut_operation_index,
                                             result_out);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(seeded_choices);
    return status;
}
