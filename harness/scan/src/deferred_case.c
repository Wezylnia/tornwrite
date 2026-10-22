#include <stdlib.h>

#include <scan/deferred_case.h>

#include "scan_internal.h"

/* Checks the arguments that the deferred functions share, and fills `campaign_out` with the target
 * and the flash geometry of `config`. */
static enum scan_status scan_deferred_campaign(const struct scan_target *target,
                                               const struct scan_config *config,
                                               struct scan_campaign *campaign_out)
{
    if (target == NULL || config == NULL || campaign_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (!target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    size_t sector_bit_count = 0U;
    if (scan_sector_bit_count(&config->flash_geometry, &sector_bit_count) != SCAN_STATUS_OK) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    campaign_out->target = target;
    campaign_out->geometry = config->flash_geometry;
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
    struct scan_campaign campaign = {0};
    enum scan_status status = scan_deferred_campaign(target, config, &campaign);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U};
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

enum scan_status scan_run_deferred_case(const struct scan_target *target,
                                        const struct scan_config *config,
                                        uint64_t cut_operation_index, uint32_t max_value_changes,
                                        struct choice_driver *choices,
                                        const struct scan_checkpoint *checkpoint,
                                        struct scan_deferred_result *result_out)
{
    if (result_out == NULL || choices == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_deferred_result){NULL, NULL, false, false};
    struct scan_campaign campaign = {0};
    enum scan_status status = scan_deferred_campaign(target, config, &campaign);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U};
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

    struct choice_driver *torn_choices = NULL;
    if (choice_create_random(config->workload_seed + offset, &torn_choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    struct scan_case scan_case = {0};
    scan_case.resolve_at_first_read = true;
    scan_case.max_value_changes = max_value_changes;
    scan_case.checkpoint = checkpoint;
    status = scan_case_create(&campaign, config->workload_seed, choices, &scan_case);
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_torn_program(scan_case.device, cut_operation_index, torn_choices) !=
            FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        struct scan_fault_outcome outcome = {false, NULL, NULL};
        status = scan_evaluate_fault(&scan_case, choices, cut_operation_index, &outcome);
        result_out->stopped = scan_case.stopped;
        result_out->choices_exhausted = choice_replay_exhausted(choices);
        if (!result_out->stopped && !result_out->choices_exhausted) {
            result_out->violation_rule = outcome.rule;
            result_out->details = outcome.details;
        }
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(torn_choices);
    return status;
}
