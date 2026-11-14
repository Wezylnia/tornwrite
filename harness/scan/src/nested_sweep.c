#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <jsonl/jsonl.h>
#include <scan/nested_sweep.h>

#include "scan_internal.h"

#define NESTED_SWEEP_SCHEMA_VERSION 1U
#define NESTED_SWEEP_CHOICE_COUNT   2U

/* The draws of every nested case: the cold device's library and its clean cuts consume none, so
 * the nested cases are the same at every cut. */
static const uint32_t nested_choices[NESTED_SWEEP_CHOICE_COUNT] = {0U, 0U};

/* One sweep. The warm case runs the update once. Its observer holds the state that precedes each
 * update operation, and releases that state when the operation completes, which proves that the
 * operation exists and that the state is the state of a cut in the update. The cold device runs the
 * nested cases of each released state, while the warm instance is suspended when its target has a
 * static binding. */
struct sweep_run {
    const struct scan_target *target;
    struct scan_campaign campaign;
    uint64_t workload_seed;
    uint64_t base_operation_count;
    uint64_t first_offset;
    uint64_t last_offset;
    uint64_t next_offset;
    struct fsim_device_state *pending;
    uint64_t pending_offset;
    struct scan_case warm_case;
    struct fsim_device *cold;
    FILE *stream;
    scan_nested_case_hook hook;
    void *hook_context;
    struct scan_nested_sweep_totals *totals;
    enum scan_status status;
};

/* The case of the cold device: the warm case's models and residency, on the cold device with no
 * library instance. The warm case owns the models, so the cold case is never destroyed. */
static struct scan_case sweep_cold_view(const struct sweep_run *run)
{
    struct scan_case view = run->warm_case;
    view.device = run->cold;
    view.adapter = NULL;
    return view;
}

/* Puts the cold device in the state of `state`. A cold device that a nested cut interrupted is
 * reopened first, which clears the interrupted flag and the cut that fired. */
static enum scan_status sweep_restore_cold(const struct sweep_run *run,
                                           const struct fsim_device_state *state)
{
    bool interrupted = false;
    if (fsim_device_is_interrupted(run->cold, &interrupted) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (interrupted && fsim_device_reopen(run->cold) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return fsim_device_state_restore(run->cold, state) == FSIM_STATUS_OK ? SCAN_STATUS_OK
                                                                         : SCAN_STATUS_DEVICE_ERROR;
}

/* Releases the library instance and the choice driver of a cold case. */
static enum scan_status sweep_release_cold(const struct sweep_run *run, struct scan_case *view,
                                           struct choice_driver *choices)
{
    scan_destroy_adapter(view);
    const enum scan_status status = fsim_device_set_choice_driver(run->cold, NULL) == FSIM_STATUS_OK
                                        ? SCAN_STATUS_OK
                                        : SCAN_STATUS_DEVICE_ERROR;
    choice_driver_destroy(choices);
    return status;
}

/* Releases the binding of the warm instance for the cold cases. A target without a suspend has no
 * binding to release. */
static enum scan_status sweep_suspend_warm(const struct sweep_run *run)
{
    if (run->target->suspend == NULL) {
        return SCAN_STATUS_OK;
    }
    return run->target->suspend(run->warm_case.adapter);
}

/* Binds the warm instance again after its cold cases. */
static enum scan_status sweep_resume_warm(const struct sweep_run *run)
{
    if (run->target->resume == NULL) {
        return SCAN_STATUS_OK;
    }
    return run->target->resume(run->warm_case.adapter);
}

/* Counts the operations of the recovery mount of the state: the operations between the creation of
 * the library instance and the end of its mount, with no cut. A mount that fails still has its
 * operations counted; the nested cases report the failure. */
static enum scan_status sweep_recovery_count(const struct sweep_run *run,
                                             const struct fsim_device_state *state,
                                             uint64_t *count_out)
{
    struct choice_driver *choices = NULL;
    if (choice_create_replay(nested_choices, NESTED_SWEEP_CHOICE_COUNT, &choices) !=
        CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    struct scan_case view = sweep_cold_view(run);
    struct fsim_stats before = {0U, 0U};
    struct fsim_stats after = {0U, 0U};
    enum scan_status status = sweep_restore_cold(run, state);
    if (status == SCAN_STATUS_OK) {
        status = scan_create_adapter(&view, choices);
    }
    if (status == SCAN_STATUS_OK && fsim_device_get_stats(run->cold, &before) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        const enum scan_status mount_status = scan_case_mount(&view);
        (void)mount_status;
    }
    if (status == SCAN_STATUS_OK && fsim_device_get_stats(run->cold, &after) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        *count_out = after.operation_count - before.operation_count;
    }
    const enum scan_status release_status = sweep_release_cold(run, &view, choices);
    return status == SCAN_STATUS_OK ? release_status : status;
}

/* Runs the nested case that cuts the first mount of the state at its `nested_offset` operation. */
static enum scan_status sweep_nested_case(const struct sweep_run *run,
                                          const struct fsim_device_state *state,
                                          uint64_t nested_offset, uint64_t *cut_out,
                                          const char **rule_out, const char **details_out)
{
    struct choice_driver *choices = NULL;
    if (choice_create_replay(nested_choices, NESTED_SWEEP_CHOICE_COUNT, &choices) !=
        CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    struct scan_case view = sweep_cold_view(run);
    enum scan_status status = sweep_restore_cold(run, state);
    if (status == SCAN_STATUS_OK) {
        status =
            scan_check_nested_mount(&view, choices, nested_offset, cut_out, rule_out, details_out);
    }
    const enum scan_status release_status = sweep_release_cold(run, &view, choices);
    return status == SCAN_STATUS_OK ? release_status : status;
}

/* Reports one nested case to the hook and the totals, and writes its violation record. */
static enum scan_status sweep_report_nested_case(struct sweep_run *run, uint64_t cut_index,
                                                 uint64_t nested_cut, const char *rule,
                                                 const char *details, uint64_t *violation_count)
{
    if (run->hook != NULL) {
        run->hook(run->hook_context, cut_index, nested_cut, rule, details);
    }
    run->totals->nested_cases++;
    if (rule == NULL) {
        return SCAN_STATUS_OK;
    }
    (*violation_count)++;
    run->totals->violations++;
    const struct scan_nested_violation violation = {.library = run->target->name,
                                                    .workload_seed = run->workload_seed,
                                                    .cut_operation_index = cut_index,
                                                    .nested_cut_operation_index = nested_cut,
                                                    .violation_rule = rule,
                                                    .details = details};
    return scan_nested_violation_write(run->stream, &violation);
}

/* Runs the nested case of every operation of the recovery mount of the state. */
static enum scan_status sweep_nested_cases(struct sweep_run *run, uint64_t cut_index,
                                           const struct fsim_device_state *state,
                                           uint64_t recovery_count, uint64_t *violation_count)
{
    enum scan_status status = SCAN_STATUS_OK;
    for (uint64_t nested = 1U; status == SCAN_STATUS_OK && nested <= recovery_count; ++nested) {
        uint64_t nested_cut = 0U;
        const char *rule = NULL;
        const char *details = NULL;
        status = sweep_nested_case(run, state, nested, &nested_cut, &rule, &details);
        if (status == SCAN_STATUS_OK) {
            status = sweep_report_nested_case(run, cut_index, nested_cut, rule, details,
                                              violation_count);
        }
    }
    return status;
}

/* Runs every nested case of the first-level cut at `offset` from the state `state`, and writes its
 * summary record. The warm instance is suspended around the cold cases and bound again after them.
 */
static enum scan_status sweep_first_level_state(struct sweep_run *run, uint64_t offset,
                                                const struct fsim_device_state *state)
{
    const uint64_t cut_index = run->base_operation_count + offset;
    uint64_t recovery_count = 0U;
    uint64_t violation_count = 0U;
    enum scan_status status = sweep_suspend_warm(run);
    const bool suspended = status == SCAN_STATUS_OK;
    if (suspended) {
        status = sweep_recovery_count(run, state, &recovery_count);
    }
    if (status == SCAN_STATUS_OK) {
        status = sweep_nested_cases(run, cut_index, state, recovery_count, &violation_count);
    }
    if (suspended) {
        const enum scan_status resume_status = sweep_resume_warm(run);
        if (status == SCAN_STATUS_OK) {
            status = resume_status;
        }
    }
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    const struct scan_nested_sweep_summary summary = {.library = run->target->name,
                                                      .workload_seed = run->workload_seed,
                                                      .cut_operation_index = cut_index,
                                                      .recovery_operation_count = recovery_count,
                                                      .nested_case_count = recovery_count,
                                                      .violation_count = violation_count};
    run->totals->first_level_cuts++;
    run->next_offset = offset + 1U;
    return scan_nested_sweep_summary_write(run->stream, &summary);
}

/* Copies the warm device's state as the held state of the first-level cut at `offset`. */
static enum scan_status sweep_hold_state(struct sweep_run *run, uint64_t offset)
{
    if (fsim_device_state_take(run->warm_case.device, &run->pending) != FSIM_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    run->pending_offset = offset;
    return SCAN_STATUS_OK;
}

/* Runs the nested cases of the held state, if any, and releases it. */
static enum scan_status sweep_release_pending(struct sweep_run *run)
{
    if (run->pending == NULL) {
        return SCAN_STATUS_OK;
    }
    struct fsim_device_state *state = run->pending;
    run->pending = NULL;
    const enum scan_status status = sweep_first_level_state(run, run->pending_offset, state);
    fsim_device_state_free(state);
    return status;
}

/* The flash observer of the warm update. The operation that completes has the index `i`, so the
 * held state, which precedes it, is the state of a cut that interrupts it; the held state is run
 * first. The state after this operation is held when its cut offset is in the range. */
static void sweep_observe_operation(void *context, uint64_t operation_index,
                                    enum fsim_trace_operation operation, uint64_t address_bytes,
                                    uint64_t length_bytes)
{
    struct sweep_run *run = context;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
    if (run->status != SCAN_STATUS_OK) {
        return;
    }
    run->status = sweep_release_pending(run);
    if (run->status != SCAN_STATUS_OK) {
        return;
    }
    const uint64_t offset = operation_index + 1U - run->base_operation_count;
    if (offset >= run->first_offset && offset <= run->last_offset) {
        run->status = sweep_hold_state(run, offset);
    }
}

/* Releases the held state without running it, when the update has no operation for its cut. */
static void sweep_discard_pending(struct sweep_run *run)
{
    fsim_device_state_free(run->pending);
    run->pending = NULL;
}

/* Creates the warm case and the cold device, runs the update with the observer attached, and
 * releases both. The state after the preload is the held state of offset 1, which the first
 * operation of the update releases. */
static enum scan_status sweep_execute(struct sweep_run *run)
{
    enum scan_status status =
        scan_case_create(&run->campaign, run->workload_seed, NULL, &run->warm_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    run->base_operation_count = run->warm_case.base_operation_count;
    const struct fsim_profile *profile = scan_campaign_profile(&run->campaign);
    if (fsim_device_create(&run->campaign.geometry, profile, &run->cold) != FSIM_STATUS_OK) {
        scan_case_destroy(&run->warm_case);
        return SCAN_STATUS_NO_MEMORY;
    }
    if (run->first_offset == 1U) {
        status = sweep_hold_state(run, 1U);
    }
    struct fsim_device *warm_device = run->warm_case.device;
    if (status == SCAN_STATUS_OK &&
        fsim_device_set_operation_observer(warm_device, sweep_observe_operation, run) ==
            FSIM_STATUS_OK) {
        status = scan_apply_update(&run->warm_case);
        if (fsim_device_set_operation_observer(warm_device, NULL, NULL) != FSIM_STATUS_OK &&
            status == SCAN_STATUS_OK) {
            status = SCAN_STATUS_DEVICE_ERROR;
        }
    } else if (status == SCAN_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = run->status;
    }
    if (status == SCAN_STATUS_OK && run->next_offset != run->last_offset + 1U) {
        status = SCAN_STATUS_INVALID_ARGUMENT;
    }
    sweep_discard_pending(run);
    fsim_device_destroy(run->cold);
    run->cold = NULL;
    scan_case_destroy(&run->warm_case);
    return status;
}

enum scan_status scan_run_nested_sweep(const struct scan_target *target,
                                       const struct scan_config *config, uint64_t first_offset,
                                       uint64_t last_offset, FILE *stream,
                                       scan_nested_case_hook hook, void *hook_context,
                                       struct scan_nested_sweep_totals *totals_out)
{
    if (target == NULL || config == NULL || stream == NULL || totals_out == NULL ||
        first_offset == 0U || last_offset < first_offset) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *totals_out = (struct scan_nested_sweep_totals){0U, 0U, 0U};
    if (target->static_binding && target->suspend == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (!target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct scan_preload_plan plan = {false, 0U};
    const enum scan_status plan_status = scan_plan_preload(target, config, &plan);
    if (plan_status != SCAN_STATUS_OK) {
        return plan_status;
    }
    if (!plan.reached) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct sweep_run run = {0};
    run.target = target;
    run.campaign = (struct scan_campaign){
        .target = target,
        .geometry = config->flash_geometry,
        .erase_starts_with_pre_program = config->erase_starts_with_pre_program,
        .retry_interrupted_update = config->retry_interrupted_update,
        .filler_put_count = plan.filler_put_count,
        .preload_before_update = config->preload_before_update,
        .resident_keys = config->resident_keys};
    run.workload_seed = config->workload_seed;
    run.first_offset = first_offset;
    run.last_offset = last_offset;
    run.next_offset = first_offset;
    run.stream = stream;
    run.hook = hook;
    run.hook_context = hook_context;
    run.totals = totals_out;
    run.status = SCAN_STATUS_OK;
    return sweep_execute(&run);
}

enum scan_status scan_nested_sweep_summary_write(FILE *stream,
                                                 const struct scan_nested_sweep_summary *summary)
{
    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", NESTED_SWEEP_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "scan_nested_sweep_summary");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", summary->library);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "workload_seed", summary->workload_seed);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "cut_operation_index", summary->cut_operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status =
            jsonl_put_uint(json, "recovery_operation_count", summary->recovery_operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "nested_case_count", summary->nested_case_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "violation_count", summary->violation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return scan_status_from_jsonl(status);
}

enum scan_status scan_nested_violation_write(FILE *stream,
                                             const struct scan_nested_violation *violation)
{
    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", NESTED_SWEEP_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "scan_nested_violation");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", violation->library);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "workload_seed", violation->workload_seed);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "cut_operation_index", violation->cut_operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "nested_cut_operation_index",
                                violation->nested_cut_operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "violation_rule", violation->violation_rule);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "details", violation->details);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return scan_status_from_jsonl(status);
}
