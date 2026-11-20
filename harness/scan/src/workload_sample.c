#include <stdlib.h>
#include <string.h>

#include "workload_internal.h"

/* A cut on a program or an erase is clean or tears the operation, by the second choice of a sample.
 */
#define WORKLOAD_FAULT_CHOICES 2U
#define WORKLOAD_TORN_CHOICE   1U
/* Sample i draws from a random driver seeded with the workload seed plus i shifted by this many
 * bits. */
#define WORKLOAD_SAMPLE_SEED_SHIFT 32U

static const struct scan_check_details workload_atomic_details = {
    .violation = "recovered state is neither the state before nor the state after the interrupted "
                 "operation",
    .oracle_failure = "oracle could not compare the recovered state",
    .pass = "recovered state matches the state before or after the interrupted operation",
};

static const struct scan_check_details workload_committed_details = {
    .violation = "recovered state differs from the state before the interrupted step",
    .oracle_failure = "oracle could not compare the recovered state",
    .pass = "recovered state matches the state before the interrupted step",
};

static bool workload_config_is_valid(const struct scan_target *target,
                                     const struct scan_workload_config *config)
{
    return target != NULL && config != NULL && config->key_count > 0U &&
           config->operation_count > 0U && config->sample_count > 0U &&
           target->supports_geometry(&config->flash_geometry);
}

/* Draws one choice below `bound`. A replay whose choices are used up or out of range names no cut
 * of the workload. */
static enum scan_status workload_pick(struct choice_driver *choices, uint32_t bound,
                                      uint32_t *value_out)
{
    switch (choice_pick(choices, bound, value_out)) {
    case CHOICE_STATUS_OK:
        return SCAN_STATUS_OK;
    case CHOICE_STATUS_NO_MEMORY:
        return SCAN_STATUS_NO_MEMORY;
    default:
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
}

/* Arms the fault that the choices give to the flash operation `operation`, the one at absolute
 * index `absolute`, and sets the fault model of the outcome. */
static enum scan_status workload_arm_fault(struct scan_case *scan_case,
                                           struct choice_driver *choices,
                                           const struct scan_update_operation *operation,
                                           uint64_t absolute, struct scan_workload_outcome *outcome)
{
    uint32_t model = 0U;
    enum fsim_status fsim_status = FSIM_STATUS_OK;

    if (operation->kind != FSIM_TRACE_OPERATION_READ) {
        const enum scan_status status = workload_pick(choices, WORKLOAD_FAULT_CHOICES, &model);
        if (status != SCAN_STATUS_OK) {
            return status;
        }
    }
    outcome->fault_model = SCAN_FAULT_CLEAN_CUT;
    if (model != WORKLOAD_TORN_CHOICE) {
        fsim_status = fsim_device_arm_clean_cut(scan_case->device, absolute, choices);
    } else if (operation->kind == FSIM_TRACE_OPERATION_PROGRAM) {
        outcome->fault_model = SCAN_FAULT_TORN_PROGRAM;
        fsim_status = fsim_device_arm_torn_program(scan_case->device, absolute, choices);
    } else {
        outcome->fault_model = SCAN_FAULT_TORN_ERASE;
        fsim_status = fsim_device_arm_torn_erase(
            scan_case->device, absolute,
            (size_t)(operation->address_bytes / scan_case->geometry.sector_size_bytes), choices);
    }
    if (fsim_status == FSIM_STATUS_CHOICE_ERROR && choice_replay_exhausted(choices)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    return fsim_status == FSIM_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

/* Draws the cut, uniform over the flash operations of the workload, and arms its fault. */
static enum scan_status workload_arm_cut(struct scan_case *scan_case, struct choice_driver *choices,
                                         const struct workload_measure *measure,
                                         struct scan_workload_outcome *outcome)
{
    uint32_t cut = 0U;

    if (measure->trace.count > UINT32_MAX) {
        return SCAN_STATUS_COUNTER_OVERFLOW;
    }
    const enum scan_status status = workload_pick(choices, (uint32_t)measure->trace.count, &cut);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    outcome->cut_operation_index = (uint64_t)cut + 1U;
    return workload_arm_fault(scan_case, choices, &measure->trace.operations[cut],
                              measure->trace.base_operation_count + outcome->cut_operation_index,
                              outcome);
}

/* Restarts the library after the cut and checks the recovered store against the step that the cut
 * stopped. */
static enum scan_status workload_check_cut(struct scan_case *scan_case,
                                           struct choice_driver *choices,
                                           const struct scan_workload_config *config,
                                           const struct workload_measure *measure,
                                           size_t step_index, struct scan_workload_outcome *outcome)
{
    const struct workload_step *step = &measure->steps[step_index];
    const enum scan_status status = workload_fill_models(scan_case, config, measure, step_index);

    outcome->interrupted_operation = step->workload_operation;
    outcome->interrupted_step = step->kind;
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    const enum scan_status restart_status = scan_restart_library(scan_case, choices);
    if (restart_status == SCAN_STATUS_READ_BUDGET_EXCEEDED) {
        outcome->rule = "recovery_did_not_end";
        outcome->details = scan_read_budget_details(scan_case);
        return SCAN_STATUS_OK;
    }
    if (restart_status != SCAN_STATUS_OK) {
        outcome->rule = "recovery_mount_failed";
        outcome->details = "library did not mount after interruption";
        return SCAN_STATUS_OK;
    }
    return scan_check_case_state(
        scan_case, choices, step->changes_state ? SCAN_STATE_BEFORE_OR_AFTER : SCAN_STATE_AFTER,
        step->changes_state ? &workload_atomic_details : &workload_committed_details,
        &outcome->rule, &outcome->details);
}

static enum scan_status workload_copy_choices(const struct choice_driver *choices,
                                              struct scan_workload_outcome *outcome)
{
    const uint32_t *values = NULL;
    size_t count = 0U;

    if (choice_get_recorded(choices, &values, &count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (count == 0U) {
        return SCAN_STATUS_OK;
    }
    outcome->choices = malloc(count * sizeof(*outcome->choices));
    if (outcome->choices == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    memcpy(outcome->choices, values, count * sizeof(*outcome->choices));
    outcome->choice_count = count;
    return SCAN_STATUS_OK;
}

/* Runs one sample of a measured workload. On failure the outcome holds no choices. */
static enum scan_status workload_sample(const struct scan_target *target,
                                        const struct scan_workload_config *config,
                                        const struct workload_measure *measure,
                                        struct choice_driver *choices,
                                        struct scan_workload_outcome *outcome)
{
    struct scan_case scan_case = {0};
    size_t step_index = 0U;

    memset(outcome, 0, sizeof(*outcome));
    outcome->fault_model = SCAN_FAULT_INVALID;
    outcome->interrupted_step = SCAN_WORKLOAD_STEP_INVALID;
    enum scan_status status = workload_case_create(target, config, choices, &scan_case);
    scan_case.full_key_count = measure->full_key_count;
    if (status == SCAN_STATUS_OK) {
        status = workload_arm_cut(&scan_case, choices, measure, outcome);
    }
    if (status == SCAN_STATUS_OK) {
        status = workload_run_until_cut(&scan_case, choices, config, measure, &step_index);
    }
    if (status == SCAN_STATUS_OK) {
        status = workload_check_cut(&scan_case, choices, config, measure, step_index, outcome);
    }
    if (status == SCAN_STATUS_OK) {
        status = workload_copy_choices(choices, outcome);
    }
    scan_case_destroy(&scan_case);
    return status;
}

void scan_workload_outcome_destroy(struct scan_workload_outcome *outcome)
{
    if (outcome != NULL) {
        free(outcome->choices);
        outcome->choices = NULL;
        outcome->choice_count = 0U;
    }
}

enum scan_status scan_run_workload_sample(const struct scan_target *target,
                                          const struct scan_workload_config *config,
                                          struct choice_driver *choices,
                                          struct scan_workload_outcome *outcome_out)
{
    struct workload_measure measure;

    if (!workload_config_is_valid(target, config) || choices == NULL || outcome_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    enum scan_status status = workload_measure_run(target, config, &measure);
    if (status == SCAN_STATUS_OK) {
        status = workload_sample(target, config, &measure, choices, outcome_out);
    }
    workload_measure_destroy(&measure);
    return status;
}

/* Runs sample `sample_index` with its seeded driver, writes its record and counts it. */
static enum scan_status workload_run_one(const struct scan_target *target,
                                         const struct scan_workload_config *config,
                                         const struct workload_measure *measure, FILE *stream,
                                         uint64_t sample_index,
                                         struct scan_workload_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_workload_outcome outcome;

    if (choice_create_random(config->workload_seed + (sample_index << WORKLOAD_SAMPLE_SEED_SHIFT),
                             &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    enum scan_status status = workload_sample(target, config, measure, choices, &outcome);
    if (status == SCAN_STATUS_OK) {
        const struct scan_workload_record record = {.library = target->name,
                                                    .workload_seed = config->workload_seed,
                                                    .key_count = config->key_count,
                                                    .operation_count = config->operation_count,
                                                    .restart_interval = config->restart_interval,
                                                    .sample_index = sample_index,
                                                    .outcome = &outcome};
        status = scan_workload_record_write(stream, &record);
    }
    if (status == SCAN_STATUS_OK) {
        ++summary->record_count;
        summary->violation_count += outcome.rule != NULL ? 1U : 0U;
    }
    scan_workload_outcome_destroy(&outcome);
    choice_driver_destroy(choices);
    return status;
}

static uint64_t workload_larger(uint64_t first, uint64_t second)
{
    return first > second ? first : second;
}

/* Raises each field of `largest` to the work of the flash operations of `trace` from
 * `first_operation` to `last_operation`, counted from 1. */
static void workload_take_largest_work(const struct scan_update_trace *trace,
                                       uint64_t first_operation, uint64_t last_operation,
                                       struct scan_flash_work *largest)
{
    struct scan_flash_work work = {0U, 0U, 0U, 0U, 0U};

    for (uint64_t operation = first_operation;
         operation <= last_operation && operation <= trace->count; ++operation) {
        const struct scan_update_operation *entry = &trace->operations[operation - 1U];

        if (entry->kind == FSIM_TRACE_OPERATION_ERASE) {
            ++work.erase_count;
        } else if (entry->kind == FSIM_TRACE_OPERATION_PROGRAM) {
            ++work.program_count;
            work.program_bytes += entry->length_bytes;
        } else {
            ++work.read_count;
            work.read_bytes += entry->length_bytes;
        }
    }
    largest->erase_count = workload_larger(largest->erase_count, work.erase_count);
    largest->program_count = workload_larger(largest->program_count, work.program_count);
    largest->program_bytes = workload_larger(largest->program_bytes, work.program_bytes);
    largest->read_count = workload_larger(largest->read_count, work.read_count);
    largest->read_bytes = workload_larger(largest->read_bytes, work.read_bytes);
}

/* Sets the largest work of a put or a delete and of a restart of the measured workload. */
static void workload_note_largest_work(const struct workload_measure *measure,
                                       struct scan_workload_summary *summary)
{
    uint64_t first_operation = 1U;

    for (size_t index = 0U; index < measure->step_count; ++index) {
        const struct workload_step *step = &measure->steps[index];

        if (step->kind == SCAN_WORKLOAD_STEP_PUT || step->kind == SCAN_WORKLOAD_STEP_DELETE) {
            workload_take_largest_work(&measure->trace, first_operation, step->last_operation,
                                       &summary->largest_write_work);
        } else if (step->kind == SCAN_WORKLOAD_STEP_RESTART) {
            workload_take_largest_work(&measure->trace, first_operation, step->last_operation,
                                       &summary->largest_restart_work);
        }
        first_operation = step->last_operation + 1U;
    }
}

enum scan_status scan_run_workload_sampling(const struct scan_target *target,
                                            const struct scan_workload_config *config,
                                            FILE *results_stream,
                                            struct scan_workload_summary *summary_out)
{
    struct workload_measure measure;

    if (!workload_config_is_valid(target, config) || results_stream == NULL ||
        summary_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    memset(summary_out, 0, sizeof(*summary_out));
    enum scan_status status = workload_measure_run(target, config, &measure);
    if (status == SCAN_STATUS_OK) {
        summary_out->flash_operation_count = measure.trace.count;
        summary_out->refused_put_count = measure.refused_put_count;
        summary_out->restart_count = measure.restart_count;
        workload_note_largest_work(&measure, summary_out);
    }
    for (uint64_t sample = 0U; status == SCAN_STATUS_OK && sample < config->sample_count;
         ++sample) {
        status = workload_run_one(target, config, &measure, results_stream, sample, summary_out);
    }
    workload_measure_destroy(&measure);
    return status;
}
