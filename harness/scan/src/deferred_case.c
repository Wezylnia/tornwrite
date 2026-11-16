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
    campaign_out->erase_starts_with_pre_program = config->erase_starts_with_pre_program;
    campaign_out->resident_keys = config->resident_keys;
    return SCAN_STATUS_OK;
}

/* Returns the offset of `operation_index` in the update when it is an operation of `kind`, and 0
 * otherwise. The first operation of the update has offset 1. */
static uint64_t scan_operation_offset(const struct scan_update_trace *trace,
                                      uint64_t operation_index, enum fsim_trace_operation kind)
{
    if (operation_index <= trace->base_operation_count) {
        return 0U;
    }
    const uint64_t offset = operation_index - trace->base_operation_count;
    if (offset > trace->count) {
        return 0U;
    }
    return trace->operations[offset - 1U].kind == kind ? offset : 0U;
}

/* Returns the number of operations of `kind` in `trace`. */
static size_t scan_count_operations_of_kind(const struct scan_update_trace *trace,
                                            enum fsim_trace_operation kind)
{
    size_t operation_count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == kind) {
            ++operation_count;
        }
    }
    return operation_count;
}

/* Writes the one-based index of each operation of `kind` in `trace` into `indices`, in order. */
static void scan_fill_operations_of_kind(const struct scan_update_trace *trace,
                                         enum fsim_trace_operation kind, uint64_t *indices)
{
    size_t next = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == kind) {
            indices[next] = trace->base_operation_count + index + 1U;
            ++next;
        }
    }
}

/* Lists the one-based indices of the operations of `kind` in the uninterrupted update, under the
 * preload plan `plan`, in order. The caller frees the array with free; no operation of the kind
 * stores NULL. */
static enum scan_status scan_list_operations_planned(const struct scan_target *target,
                                                     const struct scan_config *config,
                                                     const struct scan_preload_plan *plan,
                                                     enum fsim_trace_operation kind,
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
    const size_t operation_count =
        status == SCAN_STATUS_OK ? scan_count_operations_of_kind(&trace, kind) : 0U;
    if (status == SCAN_STATUS_OK && operation_count > 0U) {
        uint64_t *indices = malloc(operation_count * sizeof(*indices));
        if (indices == NULL) {
            status = SCAN_STATUS_NO_MEMORY;
        } else {
            scan_fill_operations_of_kind(&trace, kind, indices);
            *indices_out = indices;
        }
    }
    if (status == SCAN_STATUS_OK) {
        *count_out = operation_count;
    }
    free(trace.operations);
    return status;
}

/* Lists the operations of `kind` under the preload plan of `config`, which is found first. */
static enum scan_status scan_list_operations(const struct scan_target *target,
                                             const struct scan_config *config,
                                             enum fsim_trace_operation kind, uint64_t **indices_out,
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
    return scan_list_operations_planned(target, config, &plan, kind, indices_out, count_out);
}

enum scan_status scan_list_program_targets(const struct scan_target *target,
                                           const struct scan_config *config, uint64_t **indices_out,
                                           size_t *count_out)
{
    return scan_list_operations(target, config, FSIM_TRACE_OPERATION_PROGRAM, indices_out,
                                count_out);
}

enum scan_status scan_list_erase_targets(const struct scan_target *target,
                                         const struct scan_config *config, uint64_t **indices_out,
                                         size_t *count_out)
{
    return scan_list_operations(target, config, FSIM_TRACE_OPERATION_ERASE, indices_out, count_out);
}

enum scan_status scan_list_program_targets_planned(const struct scan_target *target,
                                                   const struct scan_config *config,
                                                   const struct scan_preload_plan *plan,
                                                   uint64_t **indices_out, size_t *count_out)
{
    return scan_list_operations_planned(target, config, plan, FSIM_TRACE_OPERATION_PROGRAM,
                                        indices_out, count_out);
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

/* Fills the outcome fields of `result_out` from a deferred run whose update ended with
 * `update_status` and whose check gave `outcome`. A run that draws its completed units from
 * `choices` and never drew them is refused with INVALID_ARGUMENT, or reported as exhausted when the
 * driver ran out. The operations after the checkpoint are counted only when the run reached its
 * checkpoint. */
static enum scan_status scan_finish_deferred_case(const struct scan_case *scan_case,
                                                  const struct choice_driver *choices,
                                                  const struct choice_driver *torn_choices,
                                                  enum scan_status update_status,
                                                  const struct scan_fault_outcome *outcome,
                                                  struct scan_deferred_result *result_out)
{
    if (scan_count_not_drawn(choices, torn_choices)) {
        if (!choice_replay_exhausted(choices)) {
            return SCAN_STATUS_INVALID_ARGUMENT;
        }
        result_out->choices_exhausted = true;
        return SCAN_STATUS_OK;
    }
    if (update_status != SCAN_STATUS_OK) {
        return update_status;
    }
    result_out->stopped = scan_case->stopped;
    result_out->choices_exhausted = choice_replay_exhausted(choices);
    result_out->completed_unit_count = scan_completed_units(torn_choices);
    result_out->settled_byte_count = scan_case->settled_byte_count;
    if (!result_out->stopped && !result_out->choices_exhausted) {
        result_out->violation_rule = outcome->rule;
        result_out->details = outcome->details;
    }
    if (!scan_case->checkpoint_reached) {
        return SCAN_STATUS_OK;
    }
    return scan_count_operations_after_checkpoint(scan_case,
                                                  &result_out->operations_after_checkpoint);
}

/* Evaluates the armed torn program of a deferred run, which applies its update, and fills the
 * outcome fields of `result_out` as scan_finish_deferred_case does. */
static enum scan_status scan_evaluate_deferred_case(struct scan_case *scan_case,
                                                    struct choice_driver *choices,
                                                    const struct choice_driver *torn_choices,
                                                    uint64_t cut_operation_index,
                                                    struct scan_deferred_result *result_out)
{
    struct scan_fault_outcome outcome = {false, NULL, NULL};
    const enum scan_status status =
        scan_evaluate_fault(scan_case, choices, cut_operation_index, &outcome);
    return scan_finish_deferred_case(scan_case, choices, torn_choices, status, &outcome,
                                     result_out);
}

/* Copies the switches and bounds of a deferred case from `config` into `scan_case`. */
static void scan_set_deferred_switches(const struct scan_config *config,
                                       struct scan_case *scan_case)
{
    scan_case->program_settles_unstable_bits = config->program_settles_unstable_bits;
    scan_case->max_mixed_bytes = config->max_mixed_bytes;
    scan_case->max_erase_deviations = config->max_erase_deviations;
    scan_case->hold_reads_until_released = config->hold_reads_until_released;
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

/* Arms the torn operation of `kind` at `cut_operation_index` on the device of `scan_case`: a torn
 * program, or a torn erase of `sector`. The torn operation draws from `choices`. */
static enum scan_status scan_arm_torn_cut(const struct scan_case *scan_case,
                                          enum fsim_trace_operation kind,
                                          uint64_t cut_operation_index, size_t sector,
                                          struct choice_driver *choices)
{
    const enum fsim_status status =
        kind == FSIM_TRACE_OPERATION_ERASE
            ? fsim_device_arm_torn_erase(scan_case->device, cut_operation_index, sector, choices)
            : fsim_device_arm_torn_program(scan_case->device, cut_operation_index, choices);
    return status == FSIM_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

/* Locates the operation that a cut of `kind` at `cut_operation_index` names in the update of
 * `plan`. It builds the campaign into `campaign_out`, stores the operation's position in the
 * update, counted from one, in `offset_out`, and for an erase stores the sector that the erase
 * covers in `sector_out`. Returns INVALID_ARGUMENT when the update has no operation of that kind at
 * that index. */
static enum scan_status
scan_deferred_cut_site(const struct scan_target *target, const struct scan_config *config,
                       const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                       enum fsim_trace_operation kind, struct scan_campaign *campaign_out,
                       uint64_t *offset_out, size_t *sector_out)
{
    enum scan_status status = scan_deferred_campaign(target, config, plan, campaign_out);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    status = scan_measure_update(campaign_out, config->workload_seed, &trace);
    uint64_t offset = 0U;
    size_t sector = 0U;
    if (status == SCAN_STATUS_OK) {
        offset = scan_operation_offset(&trace, cut_operation_index, kind);
        if (offset != 0U && kind == FSIM_TRACE_OPERATION_ERASE) {
            sector = scan_operation_sector(campaign_out, &trace.operations[offset - 1U]);
        }
    }
    free(trace.operations);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (offset == 0U) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *offset_out = offset;
    *sector_out = sector;
    return SCAN_STATUS_OK;
}

/* Runs the torn case of `kind` at `cut_operation_index`, as scan_run_deferred_case_watched
 * describes for programs. An erase case resolves interrupted erases at first access, its torn erase
 * draws from `choices` as the walk does, and it records no completed units. */
static enum scan_status scan_run_deferred_cut_watched(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, uint64_t cut_operation_index, uint32_t max_value_changes,
    enum fsim_trace_operation kind, struct choice_driver *choices,
    const struct scan_checkpoint *checkpoint, const struct scan_operation_watch *watch,
    struct scan_deferred_result *result_out)
{
    if (result_out == NULL || choices == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_deferred_result){0};
    if (watch != NULL && watch->operation == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const bool erase = kind == FSIM_TRACE_OPERATION_ERASE;
    struct scan_campaign campaign = {0};
    uint64_t offset = 0U;
    size_t sector = 0U;
    enum scan_status status = scan_deferred_cut_site(target, config, plan, cut_operation_index,
                                                     kind, &campaign, &offset, &sector);
    if (status != SCAN_STATUS_OK) {
        return status;
    }

    struct choice_driver *seeded_choices = NULL;
    if (!erase && !config->choose_completed_units &&
        choice_create_random(config->workload_seed + offset, &seeded_choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    struct choice_driver *torn_choices =
        erase || config->choose_completed_units ? choices : seeded_choices;
    struct scan_case scan_case = {0};
    scan_case.resolve_at_first_access = true;
    scan_case.resolve_erases_at_first_access = erase;
    scan_case.max_value_changes = max_value_changes;
    scan_set_deferred_switches(config, &scan_case);
    scan_case.checkpoint = checkpoint;
    scan_case.watch = watch;
    status = scan_case_create(&campaign, config->workload_seed, choices, &scan_case);
    if (status == SCAN_STATUS_OK) {
        status = scan_arm_torn_cut(&scan_case, kind, cut_operation_index, sector, torn_choices);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_evaluate_deferred_case(&scan_case, choices, torn_choices, cut_operation_index,
                                             result_out);
    }
    if (status == SCAN_STATUS_OK && erase) {
        result_out->completed_unit_count = 0U;
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(seeded_choices);
    return status;
}

enum scan_status scan_run_deferred_case_watched(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, uint64_t cut_operation_index, uint32_t max_value_changes,
    struct choice_driver *choices, const struct scan_checkpoint *checkpoint,
    const struct scan_operation_watch *watch, struct scan_deferred_result *result_out)
{
    return scan_run_deferred_cut_watched(target, config, plan, cut_operation_index,
                                         max_value_changes, FSIM_TRACE_OPERATION_PROGRAM, choices,
                                         checkpoint, watch, result_out);
}

enum scan_status scan_run_deferred_erase_case_watched(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, uint64_t cut_operation_index, uint32_t max_value_changes,
    struct choice_driver *choices, const struct scan_checkpoint *checkpoint,
    const struct scan_operation_watch *watch, struct scan_deferred_result *result_out)
{
    return scan_run_deferred_cut_watched(target, config, plan, cut_operation_index,
                                         max_value_changes, FSIM_TRACE_OPERATION_ERASE, choices,
                                         checkpoint, watch, result_out);
}

/* The state of a deferred cut: the case of the cut's campaign, held at the flash state before the
 * program request at the cut, and the values that every run of the cut needs. `capture_choices` is
 * the driver attached to the device while the state is captured; the case draws nothing before the
 * cut, so no run takes its draws from it. */
struct scan_deferred_cut {
    struct scan_case scan_case;
    struct choice_driver *capture_choices;
    uint64_t cut_operation_index;
    uint64_t workload_seed;
    uint64_t offset;
    bool choose_completed_units;
};

/* Creates the case of `cut` on `campaign` and runs its update up to the cut, where the capture of
 * the device stores the request and the state before it. The update must reach the cut with a
 * program request, and the draws before the cut must be none. */
static enum scan_status scan_capture_cut(const struct scan_campaign *campaign,
                                         struct scan_deferred_cut *cut)
{
    struct scan_case *scan_case = &cut->scan_case;
    enum scan_status status =
        scan_case_create(campaign, cut->workload_seed, cut->capture_choices, scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    const enum fsim_status arm_status =
        fsim_device_arm_program_capture(scan_case->device, cut->cut_operation_index);
    if (arm_status == FSIM_STATUS_INVALID_ARGUMENT) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (arm_status == FSIM_STATUS_NO_MEMORY) {
        return SCAN_STATUS_NO_MEMORY;
    }
    if (arm_status != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    status = scan_apply_update(scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    bool stored = false;
    if (fsim_device_program_capture_stored(scan_case->device, &stored) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (!stored) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t *drawn_values = NULL;
    size_t drawn_count = 0U;
    if (choice_get_recorded(cut->capture_choices, &drawn_values, &drawn_count) !=
        CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return drawn_count == 0U ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

enum scan_status scan_deferred_cut_create(const struct scan_target *target,
                                          const struct scan_config *config,
                                          const struct scan_preload_plan *plan,
                                          uint64_t cut_operation_index, uint32_t max_value_changes,
                                          struct scan_deferred_cut **cut_out)
{
    if (cut_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *cut_out = NULL;
    struct scan_campaign campaign = {0};
    enum scan_status status = scan_deferred_campaign(target, config, plan, &campaign);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    struct scan_deferred_cut *cut = calloc(1U, sizeof(*cut));
    if (cut == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    cut->cut_operation_index = cut_operation_index;
    cut->workload_seed = config->workload_seed;
    cut->choose_completed_units = config->choose_completed_units;
    cut->scan_case.resolve_at_first_access = true;
    cut->scan_case.max_value_changes = max_value_changes;
    scan_set_deferred_switches(config, &cut->scan_case);
    if (choice_create_prefix(NULL, 0U, &cut->capture_choices) != CHOICE_STATUS_OK) {
        free(cut);
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_capture_cut(&campaign, cut);
    if (status != SCAN_STATUS_OK) {
        scan_deferred_cut_destroy(cut);
        return status;
    }
    cut->offset = cut_operation_index - cut->scan_case.base_operation_count;
    scan_destroy_adapter(&cut->scan_case);
    *cut_out = cut;
    return SCAN_STATUS_OK;
}

/* Prepares `cut_state` for a run: its checkpoint and its per-run counters, a new instance number,
 * and the run's driver on the device, which the restored state then uses. */
static enum scan_status scan_begin_cut_run(struct scan_deferred_cut *cut_state,
                                           struct choice_driver *choices,
                                           const struct scan_checkpoint *checkpoint)
{
    struct scan_case *scan_case = &cut_state->scan_case;
    scan_case->checkpoint = checkpoint;
    scan_case->stopped = false;
    scan_case->checkpoint_reached = false;
    scan_case->operations_at_checkpoint = 0U;
    scan_case->settled_byte_count = 0U;
    scan_case->instance_number = 1U;
    if (fsim_device_set_choice_driver(scan_case->device, choices) != FSIM_STATUS_OK ||
        fsim_device_restore_program_capture(scan_case->device) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

enum scan_status scan_deferred_cut_run(struct scan_deferred_cut *cut, struct choice_driver *choices,
                                       const struct scan_checkpoint *checkpoint,
                                       struct scan_deferred_result *result_out)
{
    if (cut == NULL || choices == NULL || result_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_deferred_result){0};
    struct choice_driver *seeded_choices = NULL;
    if (!cut->choose_completed_units && choice_create_random(cut->workload_seed + cut->offset,
                                                             &seeded_choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    struct choice_driver *torn_choices = cut->choose_completed_units ? choices : seeded_choices;
    struct scan_case *scan_case = &cut->scan_case;
    struct scan_fault_outcome outcome = {false, NULL, NULL};
    enum scan_status status = scan_begin_cut_run(cut, choices, checkpoint);
    if (status == SCAN_STATUS_OK && fsim_device_replay_program_capture(
                                        scan_case->device, torn_choices) != FSIM_STATUS_POWER_CUT) {
        status = SCAN_STATUS_IO_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status =
            scan_evaluate_applied_fault(scan_case, choices, cut->cut_operation_index, &outcome);
    }
    status =
        scan_finish_deferred_case(scan_case, choices, torn_choices, status, &outcome, result_out);
    scan_destroy_adapter(scan_case);
    scan_case->checkpoint = NULL;
    choice_driver_destroy(seeded_choices);
    return status;
}

void scan_deferred_cut_destroy(struct scan_deferred_cut *cut)
{
    if (cut == NULL) {
        return;
    }
    scan_case_destroy(&cut->scan_case);
    choice_driver_destroy(cut->capture_choices);
    free(cut);
}
