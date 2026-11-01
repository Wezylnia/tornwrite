#include <stdlib.h>
#include <string.h>

#include "sample_internal.h"

/* A cut on a program or an erase is clean or tears the operation, by the second choice of a sample.
 */
#define SAMPLE_FAULT_CHOICES 2U
#define SAMPLE_TORN_CHOICE   1U
/* Sample i draws from a random driver seeded with the workload seed plus i shifted by this many
 * bits. */
#define SAMPLE_SEED_SHIFT 32U

#define SAMPLE_STATE_DETAILS_BEFORE_OR_AFTER                                                       \
    "recovered state is neither the state before nor the state after the interrupted operation"
#define SAMPLE_STATE_DETAILS_GROUP                                                                 \
    "recovered state is neither the state before nor the state after the interrupted commit"
#define SAMPLE_STATE_DETAILS_COMMITTED                                                             \
    "recovered state differs from the state before the interrupted operation"
#define SAMPLE_STATE_DETAILS_COLLECT "the content after the interrupted collect differs from before"
#define SAMPLE_STATE_DETAILS_TRANSACTION                                                           \
    "the recovered state holds a change of a transaction that never committed"

static bool sample_config_is_valid(const struct scan_target *target,
                                   const struct maintenance_config *config)
{
    return target != NULL && config != NULL && target->supports_geometry(&config->geometry);
}

/* Draws one choice below `bound`. A replay whose choices are used up or out of range names no cut
 * of the workload. */
static enum maintenance_status sample_pick(struct choice_driver *choices, uint32_t bound,
                                           uint32_t *value_out)
{
    switch (choice_pick(choices, bound, value_out)) {
    case CHOICE_STATUS_OK:
        return MAINTENANCE_STATUS_OK;
    case CHOICE_STATUS_NO_MEMORY:
        return MAINTENANCE_STATUS_NO_MEMORY;
    default:
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
}

/* Arms the fault that the choices give to the flash operation `entry`, the one at absolute index
 * `absolute`, and sets the fault model of the outcome. */
static enum maintenance_status sample_arm_fault(struct maintenance_executor *executor,
                                                const struct maintenance_trace_entry *entry,
                                                uint64_t absolute,
                                                const struct fsim_geometry *geometry,
                                                struct maintenance_sample_outcome *outcome)
{
    uint32_t model = 0U;
    enum fsim_status fsim_status = FSIM_STATUS_OK;

    if (entry->kind != FSIM_TRACE_OPERATION_READ) {
        const enum maintenance_status status =
            sample_pick(executor->choices, SAMPLE_FAULT_CHOICES, &model);
        if (status != MAINTENANCE_STATUS_OK) {
            return status;
        }
    }
    outcome->fault_model = MAINTENANCE_FAULT_CLEAN_CUT;
    if (model != SAMPLE_TORN_CHOICE) {
        fsim_status = fsim_device_arm_clean_cut(executor->device, absolute, executor->choices);
    } else if (entry->kind == FSIM_TRACE_OPERATION_PROGRAM) {
        outcome->fault_model = MAINTENANCE_FAULT_TORN_PROGRAM;
        fsim_status = fsim_device_arm_torn_program(executor->device, absolute, executor->choices);
    } else {
        outcome->fault_model = MAINTENANCE_FAULT_TORN_ERASE;
        fsim_status = fsim_device_arm_torn_erase(
            executor->device, absolute,
            (size_t)(entry->address_bytes / geometry->sector_size_bytes), executor->choices);
    }
    if (fsim_status == FSIM_STATUS_CHOICE_ERROR && choice_replay_exhausted(executor->choices)) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    return fsim_status == FSIM_STATUS_OK ? MAINTENANCE_STATUS_OK : MAINTENANCE_STATUS_DEVICE_ERROR;
}

/* Draws the cut, uniform over the flash operations of the workload, and arms its fault. A workload
 * without a flash operation has no cut to draw. */
static enum maintenance_status sample_arm_cut(struct maintenance_executor *executor,
                                              const struct maintenance_measure *measure,
                                              const struct fsim_geometry *geometry,
                                              struct maintenance_sample_outcome *outcome)
{
    uint32_t cut = 0U;

    if (measure->trace_count > UINT32_MAX) {
        return MAINTENANCE_STATUS_COUNTER_OVERFLOW;
    }
    const enum maintenance_status status =
        sample_pick(executor->choices, (uint32_t)measure->trace_count, &cut);
    if (status != MAINTENANCE_STATUS_OK) {
        return status;
    }
    outcome->cut_operation_index = (uint64_t)cut + 1U;
    return sample_arm_fault(executor, &measure->trace[cut],
                            measure->base_operation_count + outcome->cut_operation_index, geometry,
                            outcome);
}

/* Runs the steps of the workload until the device is interrupted, and sets `*step_out` to the index
 * of the step that the cut stopped. Returns DEVICE_ERROR when the workload ends without an
 * interruption, and the status of a step that fails while the device is not interrupted. */
static enum maintenance_status sample_run_until_cut(struct maintenance_executor *executor,
                                                    size_t *step_out)
{
    for (size_t index = 0U; index < executor->operation_count; ++index) {
        const enum maintenance_status status = maintenance_executor_step(executor, index);
        bool stopped = false;

        if (fsim_device_is_interrupted(executor->device, &stopped) != FSIM_STATUS_OK) {
            return MAINTENANCE_STATUS_DEVICE_ERROR;
        }
        if (stopped) {
            *step_out = index;
            return MAINTENANCE_STATUS_OK;
        }
        if (status != MAINTENANCE_STATUS_OK) {
            return status;
        }
    }
    return MAINTENANCE_STATUS_DEVICE_ERROR;
}

/* What the recovered store of the interrupted step must hold, and the name of a violation. */
static struct maintenance_recovery_check sample_expectation(const struct maintenance_step *step,
                                                            const uint8_t *key, size_t key_length)
{
    struct maintenance_recovery_check check = {.state = MAINTENANCE_RECOVERY_COMMITTED,
                                               .violation_details = SAMPLE_STATE_DETAILS_COMMITTED,
                                               .key = key,
                                               .key_length = key_length};

    switch (step->kind) {
    case WL_OPERATION_PUT:
    case WL_OPERATION_DELETE:
        if (step->in_transaction) {
            check.override_rule = MAINTENANCE_RULE_ABORTED_TRANSACTION_VISIBLE;
            check.violation_details = SAMPLE_STATE_DETAILS_TRANSACTION;
        } else if (step->accepted) {
            check.state = MAINTENANCE_RECOVERY_KEY_ATOMIC;
            check.violation_details = SAMPLE_STATE_DETAILS_BEFORE_OR_AFTER;
        }
        break;
    case WL_OPERATION_TRANSACTION_COMMIT:
        if (step->accepted) {
            check.state = MAINTENANCE_RECOVERY_GROUP_ATOMIC;
            check.violation_details = SAMPLE_STATE_DETAILS_GROUP;
        } else {
            check.override_rule = MAINTENANCE_RULE_ABORTED_TRANSACTION_VISIBLE;
            check.violation_details = SAMPLE_STATE_DETAILS_TRANSACTION;
        }
        break;
    case WL_OPERATION_TRANSACTION_ABORT:
        check.override_rule = MAINTENANCE_RULE_ABORTED_TRANSACTION_VISIBLE;
        check.violation_details = SAMPLE_STATE_DETAILS_TRANSACTION;
        break;
    case WL_OPERATION_COLLECT:
        check.override_rule = MAINTENANCE_RULE_COLLECT_CHANGED_CONTENT;
        check.violation_details = SAMPLE_STATE_DETAILS_COLLECT;
        break;
    case WL_OPERATION_GET:
    case WL_OPERATION_RESTART:
    case WL_OPERATION_SNAPSHOT_CHECK:
    case WL_OPERATION_TRANSACTION_BEGIN:
    default:
        break;
    }
    return check;
}

/* Restarts the library after the cut: the instance is dropped, the flash is reopened, and a new
 * instance mounts the image. `*mounted_out` is false when the mount fails. */
static enum maintenance_status sample_restart_library(struct maintenance_executor *executor,
                                                      bool *mounted_out)
{
    executor->target->destroy(executor->adapter);
    executor->adapter = NULL;
    if (fsim_device_reopen(executor->device) != FSIM_STATUS_OK ||
        fsim_device_set_choice_driver(executor->device, executor->choices) != FSIM_STATUS_OK ||
        executor->target->create(executor->device, &executor->adapter) != SCAN_STATUS_OK) {
        return MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    executor->store = executor->target->as_store(executor->adapter);
    *mounted_out = executor->target->mount(executor->adapter) == SCAN_STATUS_OK;
    return MAINTENANCE_STATUS_OK;
}

/* Checks the recovered store against the models of the interrupted step. */
static enum maintenance_status sample_check_models(struct maintenance_executor *executor,
                                                   const struct maintenance_measure *measure,
                                                   size_t step_index,
                                                   struct maintenance_sample_outcome *outcome)
{
    const struct maintenance_step *step = &measure->steps[step_index];
    struct ref_model *before = NULL;
    struct ref_model *after = NULL;
    uint8_t key[WL_KEY_BYTES];
    enum maintenance_status status =
        maintenance_models_after_steps(measure, executor->key_count, step_index, &before);

    if (status == MAINTENANCE_STATUS_OK) {
        status =
            maintenance_models_after_steps(measure, executor->key_count, step_index + 1U, &after);
    }
    if (status == MAINTENANCE_STATUS_OK && wl_encode_key(step->key_id, key) != WL_STATUS_OK) {
        status = MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    if (status == MAINTENANCE_STATUS_OK) {
        const struct maintenance_recovery_check check = sample_expectation(step, key, sizeof(key));

        status =
            maintenance_check_recovery(executor, executor->choices, &check, before, after,
                                       measure->full_key_count, &outcome->rule, &outcome->details);
    }
    ref_model_destroy(after);
    ref_model_destroy(before);
    return status;
}

/* Restarts the library after the cut and checks the recovered store against the step that the cut
 * stopped. */
static enum maintenance_status sample_check_cut(struct maintenance_executor *executor,
                                                const struct maintenance_measure *measure,
                                                size_t step_index,
                                                struct maintenance_sample_outcome *outcome)
{
    bool mounted = false;

    outcome->interrupted_operation = (uint64_t)step_index + 1U;
    outcome->interrupted_kind = measure->steps[step_index].kind;
    const enum maintenance_status status = sample_restart_library(executor, &mounted);
    if (status != MAINTENANCE_STATUS_OK) {
        return status;
    }
    if (!mounted) {
        outcome->rule = MAINTENANCE_RULE_RECOVERY_MOUNT_FAILED;
        outcome->details = "library did not mount after interruption";
        return MAINTENANCE_STATUS_OK;
    }
    return sample_check_models(executor, measure, step_index, outcome);
}

static enum maintenance_status sample_copy_choices(const struct choice_driver *choices,
                                                   struct maintenance_sample_outcome *outcome)
{
    const uint32_t *values = NULL;
    size_t count = 0U;

    if (choice_get_recorded(choices, &values, &count) != CHOICE_STATUS_OK) {
        return MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    if (count == 0U) {
        return MAINTENANCE_STATUS_OK;
    }
    outcome->choices = malloc(count * sizeof(*outcome->choices));
    if (outcome->choices == NULL) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    }
    memcpy(outcome->choices, values, count * sizeof(*outcome->choices));
    outcome->choice_count = count;
    return MAINTENANCE_STATUS_OK;
}

/* Runs one sample of a measured workload. On failure the outcome holds no choices. */
static enum maintenance_status sample_run(const struct scan_target *target,
                                          const struct maintenance_config *config,
                                          const struct maintenance_measure *measure,
                                          struct choice_driver *choices,
                                          struct maintenance_sample_outcome *outcome)
{
    struct maintenance_executor executor;
    size_t step_index = 0U;

    memset(outcome, 0, sizeof(*outcome));
    outcome->fault_model = MAINTENANCE_FAULT_NONE;
    enum maintenance_status status =
        maintenance_executor_open(&executor, target, config, choices, false);
    if (status == MAINTENANCE_STATUS_OK) {
        status = sample_arm_cut(&executor, measure, &config->geometry, outcome);
    }
    if (status == MAINTENANCE_STATUS_OK) {
        status = sample_run_until_cut(&executor, &step_index);
    }
    if (status == MAINTENANCE_STATUS_OK) {
        status = sample_check_cut(&executor, measure, step_index, outcome);
    }
    if (status == MAINTENANCE_STATUS_OK) {
        status = sample_copy_choices(choices, outcome);
    }
    maintenance_executor_close(&executor);
    return status;
}

void maintenance_sample_outcome_destroy(struct maintenance_sample_outcome *outcome)
{
    if (outcome != NULL) {
        free(outcome->choices);
        outcome->choices = NULL;
        outcome->choice_count = 0U;
    }
}

enum maintenance_status maintenance_run_sample(const struct scan_target *target,
                                               const struct maintenance_config *config,
                                               struct choice_driver *choices,
                                               struct maintenance_sample_outcome *outcome_out)
{
    struct maintenance_measure measure;

    if (!sample_config_is_valid(target, config) || choices == NULL || outcome_out == NULL) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    enum maintenance_status status = maintenance_measure_run(target, config, &measure);
    if (status == MAINTENANCE_STATUS_OK) {
        status = sample_run(target, config, &measure, choices, outcome_out);
    }
    maintenance_measure_destroy(&measure);
    return status;
}

/* Writes the record of the sample of `config` that `outcome` describes, with the counts of the
 * uninterrupted run `run`. */
static enum maintenance_status sample_write_record(const struct scan_target *target,
                                                   const struct maintenance_config *config,
                                                   const struct maintenance_summary *run,
                                                   const struct maintenance_sample_outcome *outcome,
                                                   FILE *stream)
{
    const struct maintenance_record record = {
        .library = target->name,
        .config = config,
        .summary = run,
        .fault_model = outcome->fault_model,
        .cut_operation_index = outcome->cut_operation_index,
        .interrupted_operation = outcome->interrupted_operation,
        .choices = outcome->choices,
        .choice_count = outcome->choice_count,
        .violation = {.rule = outcome->rule, .operation = 0U, .details = outcome->details}};

    return maintenance_record_write(stream, &record);
}

/* Runs sample `index` with its seeded driver, writes its record and counts it. */
static enum maintenance_status sample_run_one(const struct scan_target *target,
                                              const struct maintenance_config *config,
                                              const struct maintenance_measure *measure,
                                              FILE *stream, uint64_t index,
                                              struct maintenance_sampling_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct maintenance_sample_outcome outcome;

    if (choice_create_random(config->workload_seed + (index << SAMPLE_SEED_SHIFT), &choices) !=
        CHOICE_STATUS_OK) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    }
    enum maintenance_status status = sample_run(target, config, measure, choices, &outcome);
    if (status == MAINTENANCE_STATUS_OK) {
        status = sample_write_record(target, config, &summary->run, &outcome, stream);
    }
    if (status == MAINTENANCE_STATUS_OK) {
        ++summary->record_count;
        summary->violation_count += outcome.rule != NULL ? 1U : 0U;
    }
    maintenance_sample_outcome_destroy(&outcome);
    choice_driver_destroy(choices);
    return status;
}

/* Writes the record of the uninterrupted run, which names the rule that it violated, and counts
 * it as the only record of the campaign. */
static enum maintenance_status
sample_write_violated_run(const struct scan_target *target, const struct maintenance_config *config,
                          FILE *stream, struct maintenance_sampling_summary *summary)
{
    const struct maintenance_record record = {.library = target->name,
                                              .config = config,
                                              .summary = &summary->run,
                                              .fault_model = MAINTENANCE_FAULT_NONE,
                                              .violation = summary->run.violation};
    const enum maintenance_status status = maintenance_record_write(stream, &record);

    if (status == MAINTENANCE_STATUS_OK) {
        summary->record_count = 1U;
        summary->violation_count = 1U;
    }
    return status;
}

enum maintenance_status maintenance_run_sampling(const struct scan_target *target,
                                                 const struct maintenance_config *config,
                                                 uint64_t sample_count, FILE *results_stream,
                                                 struct maintenance_sampling_summary *summary_out)
{
    struct maintenance_measure measure;

    if (!sample_config_is_valid(target, config) || sample_count == 0U || results_stream == NULL ||
        summary_out == NULL) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    memset(summary_out, 0, sizeof(*summary_out));
    enum maintenance_status status = maintenance_run(target, config, &summary_out->run);
    if (status != MAINTENANCE_STATUS_OK) {
        return status;
    }
    if (summary_out->run.violation.rule != NULL) {
        return sample_write_violated_run(target, config, results_stream, summary_out);
    }
    status = maintenance_measure_run(target, config, &measure);
    if (status == MAINTENANCE_STATUS_OK) {
        summary_out->flash_operation_count = measure.trace_count;
    }
    for (uint64_t index = 0U; status == MAINTENANCE_STATUS_OK && index < sample_count; ++index) {
        status = sample_run_one(target, config, &measure, results_stream, index, summary_out);
    }
    maintenance_measure_destroy(&measure);
    return status;
}

/* Maps the failure of the construction of a replay driver to the status of a replay. */
static enum maintenance_status sample_replay_driver_status(enum choice_status status)
{
    switch (status) {
    case CHOICE_STATUS_OK:
        return MAINTENANCE_STATUS_OK;
    case CHOICE_STATUS_NO_MEMORY:
        return MAINTENANCE_STATUS_NO_MEMORY;
    case CHOICE_STATUS_COUNTER_OVERFLOW:
        return MAINTENANCE_STATUS_COUNTER_OVERFLOW;
    default:
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
}

enum maintenance_status maintenance_replay_record(const struct scan_target *target,
                                                  const struct maintenance_config *config,
                                                  const uint32_t *choices, size_t choice_count,
                                                  FILE *results_stream)
{
    struct maintenance_summary run;
    struct maintenance_sample_outcome outcome = {0};
    struct choice_driver *driver = NULL;

    if (!sample_config_is_valid(target, config) || results_stream == NULL ||
        (choices == NULL && choice_count > 0U)) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    enum maintenance_status status = maintenance_run(target, config, &run);
    if (status == MAINTENANCE_STATUS_OK && run.violation.rule != NULL) {
        status = MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    if (status == MAINTENANCE_STATUS_OK) {
        status = sample_replay_driver_status(choice_create_replay(choices, choice_count, &driver));
    }
    if (status == MAINTENANCE_STATUS_OK) {
        status = maintenance_run_sample(target, config, driver, &outcome);
    }
    if (status == MAINTENANCE_STATUS_OK) {
        status = sample_write_record(target, config, &run, &outcome, results_stream);
    }
    maintenance_sample_outcome_destroy(&outcome);
    choice_driver_destroy(driver);
    return status;
}
