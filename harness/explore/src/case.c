#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <explore/explore.h>
#include <scan/deferred_case.h>

#include "progress.h"
#include "state_set.h"

/* What the checkpoint of each run records: the state set, whether pruning is on, whether the
 * current run was pruned, the driver of the current run, the choices before the checkpoint of the
 * last run that reached a new state, the first failure of the set, the watch that observes the
 * runs, or NULL when nothing observes them, and the cut state that the runs share when nothing
 * observes them, or NULL when a watch is set, and the place of the case in a campaign that reports
 * its progress, or NULL when nothing is reported. */
struct explore_walk {
    struct explore_state_set *states;
    const struct choice_driver *driver;
    struct scan_deferred_cut *cut;
    bool prune_states;
    bool pruned;
    /* True when the cut is an interrupted erase, whose runs share no cut state. */
    bool erase_cut;
    const struct scan_preload_plan *plan;
    const struct explore_run_watch *watch;
    const struct explore_case_progress *where;
    uint32_t *passed_choices;
    size_t passed_count;
    enum scan_status status;
};

/* Keeps a copy of the choices that the current run recorded before its checkpoint. */
static enum scan_status explore_keep_passed_choices(struct explore_walk *walk)
{
    const uint32_t *choices = NULL;
    size_t count = 0U;
    if (choice_get_recorded(walk->driver, &choices, &count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    uint32_t *copy = NULL;
    if (count > 0U) {
        copy = malloc(count * sizeof(*copy));
        if (copy == NULL) {
            return SCAN_STATUS_NO_MEMORY;
        }
        memcpy(copy, choices, count * sizeof(*copy));
    }
    free(walk->passed_choices);
    walk->passed_choices = copy;
    walk->passed_count = count;
    return SCAN_STATUS_OK;
}

/* Tells whether the current run recorded the kept choices before its checkpoint. The same choices
 * give the same checkpoint state, so such a run is a continuation of the kept state. */
static enum scan_status explore_matches_passed_choices(const struct explore_walk *walk,
                                                       bool *matches_out)
{
    const uint32_t *choices = NULL;
    size_t count = 0U;
    if (choice_get_recorded(walk->driver, &choices, &count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *matches_out = count == walk->passed_count;
    for (size_t index = 0U; *matches_out && index < count; ++index) {
        *matches_out = choices[index] == walk->passed_choices[index];
    }
    return SCAN_STATUS_OK;
}

/* Handles a checkpoint state that an earlier run reached. With pruning on, the run stops unless it
 * is a continuation of that state. */
static enum scan_status explore_revisit_state(struct explore_walk *walk)
{
    if (!walk->prune_states) {
        return SCAN_STATUS_OK;
    }
    bool matches = false;
    const enum scan_status status = explore_matches_passed_choices(walk, &matches);
    if (status == SCAN_STATUS_OK && !matches) {
        walk->pruned = true;
    }
    return status;
}

/* Adds the checkpoint state to the set. A new state keeps the run's choices as the reference for
 * its continuations. A state that an earlier run reached continues only when the run is a
 * continuation of it, or stops the run when pruning is on. */
static bool explore_checkpoint(void *context, uint64_t flash_digest, uint64_t first_values_digest,
                               const uint8_t *value, size_t value_length, bool present)
{
    struct explore_walk *walk = context;
    const uint64_t key =
        explore_state_key(flash_digest, first_values_digest, present, value, value_length);
    bool inserted = false;
    walk->status = explore_state_set_insert(walk->states, key, &inserted);
    if (walk->status == SCAN_STATUS_OK) {
        walk->status = inserted ? explore_keep_passed_choices(walk) : explore_revisit_state(walk);
    }
    return walk->status == SCAN_STATUS_OK && !walk->pruned;
}

/* Keeps the first violating run: its rule, its details, and a copy of its choices. */
static enum scan_status explore_keep_first_violation(struct explore_case_result *result,
                                                     const char *rule, const char *details,
                                                     const struct choice_driver *driver)
{
    const uint32_t *choices = NULL;
    size_t choice_count = 0U;
    if (choice_get_recorded(driver, &choices, &choice_count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    uint32_t *copy = NULL;
    if (choice_count > 0U) {
        copy = malloc(choice_count * sizeof(*copy));
        if (copy == NULL) {
            return SCAN_STATUS_NO_MEMORY;
        }
        memcpy(copy, choices, choice_count * sizeof(*copy));
    }
    result->violation_rule = rule;
    result->details = details;
    result->first_violation_run = result->run_count;
    result->violation_choices = copy;
    result->violation_choice_count = choice_count;
    return SCAN_STATUS_OK;
}

/* Counts the run in `result` and records its outcome: a pruned run, a violation, or a pass. */
static enum scan_status explore_account_run(struct explore_case_result *result,
                                            const struct explore_walk *walk,
                                            const struct scan_deferred_result *run,
                                            const struct choice_driver *driver)
{
    ++result->run_count;
    if (walk->pruned) {
        ++result->pruned_run_count;
        return SCAN_STATUS_OK;
    }
    if (run->violation_rule == NULL) {
        return SCAN_STATUS_OK;
    }
    ++result->violating_run_count;
    if (result->first_violation_run == 0U) {
        return explore_keep_first_violation(result, run->violation_rule, run->details, driver);
    }
    return SCAN_STATUS_OK;
}

/* Computes the depth-first successor of the choices that `driver` recorded. The successor's
 * buffer holds at least one value, so that an empty sequence still has a valid output. */
static enum scan_status explore_successor(const struct choice_driver *driver, uint32_t **next_out,
                                          size_t *next_count_out, bool *done_out)
{
    const uint32_t *values = NULL;
    const uint32_t *bounds = NULL;
    size_t count = 0U;
    size_t bound_count = 0U;
    if (choice_get_recorded(driver, &values, &count) != CHOICE_STATUS_OK ||
        choice_get_bounds(driver, &bounds, &bound_count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const size_t capacity = count > 0U ? count : 1U;
    uint32_t *next = malloc(capacity * sizeof(*next));
    if (next == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    size_t next_count = 0U;
    const enum scan_status status =
        explore_next_sequence(values, bounds, count, next, capacity, &next_count, done_out);
    if (status != SCAN_STATUS_OK) {
        free(next);
        return status;
    }
    *next_out = next;
    *next_count_out = next_count;
    return SCAN_STATUS_OK;
}

/* Tells whether `watch` is absent or sets every function that the walk calls. */
static bool explore_watch_is_complete(const struct explore_run_watch *watch)
{
    return watch == NULL ||
           (watch->begin_run != NULL && watch->operation != NULL && watch->end_run != NULL);
}

/* Calls `begin_run` of the walk's watch with the number of the run that starts. */
static enum scan_status explore_begin_run(const struct explore_walk *walk, uint64_t run_number)
{
    if (walk->watch == NULL) {
        return SCAN_STATUS_OK;
    }
    return walk->watch->begin_run(walk->watch->context, run_number);
}

/* Calls `run_outcome` of the walk's watch with the number of the run that ended, whether it was
 * pruned, and the rule that the run violated, or NULL. */
static void explore_report_outcome(const struct explore_walk *walk, uint64_t run_number,
                                   bool pruned, const char *violation_rule)
{
    if (walk->watch != NULL && walk->watch->run_outcome != NULL) {
        walk->watch->run_outcome(walk->watch->context, run_number, pruned, violation_rule);
    }
}

/* Calls `end_run` of the walk's watch with the number of the run that ended and the choices that
 * `driver` recorded for it. */
static enum scan_status explore_end_run(const struct explore_walk *walk, uint64_t run_number,
                                        const struct choice_driver *driver)
{
    if (walk->watch == NULL) {
        return SCAN_STATUS_OK;
    }
    const uint32_t *choices = NULL;
    size_t choice_count = 0U;
    if (choice_get_recorded(driver, &choices, &choice_count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return walk->watch->end_run(walk->watch->context, run_number, choices, choice_count);
}

/* Stores in `storage` the scan operation watch that reports the flash operations of a run to the
 * walk's watch, and returns it. Returns NULL when the walk has no watch. */
static const struct scan_operation_watch *
explore_operation_watch(const struct explore_walk *walk, struct scan_operation_watch *storage)
{
    if (walk->watch == NULL) {
        return NULL;
    }
    storage->operation = walk->watch->operation;
    storage->context = walk->watch->context;
    return storage;
}

/* Reports the runs of the case so far when the walk reports progress and the run count is a
 * multiple of the interval. */
static enum scan_status explore_report_progress(const struct explore_walk *walk,
                                                const struct explore_case_result *result)
{
    if (walk->where == NULL || result->run_count % walk->where->progress->interval_runs != 0U) {
        return SCAN_STATUS_OK;
    }
    return explore_progress_report(walk->where, result->run_count, result->violating_run_count,
                                   false);
}

/* Runs the case once with a prefix driver of `prefix`. The run is reported to the walk's watch
 * before and after it, the run is accounted for, and the successor sequence is computed. */
static enum scan_status
explore_run_sequence(const struct scan_target *target, const struct scan_config *config,
                     uint64_t cut_operation_index, const struct explore_limits *limits,
                     struct explore_walk *walk, const uint32_t *prefix, size_t prefix_count,
                     struct explore_case_result *result, uint32_t **next_out,
                     size_t *next_count_out, bool *done_out)
{
    struct choice_driver *driver = NULL;
    if (choice_create_prefix(prefix, prefix_count, &driver) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    const struct scan_checkpoint checkpoint = {.continue_case = explore_checkpoint,
                                               .context = walk};
    struct scan_operation_watch operation_watch = {0};
    walk->driver = driver;
    walk->pruned = false;
    struct scan_deferred_result run = {0};
    enum scan_status status = explore_begin_run(walk, result->run_count + 1U);
    if (status == SCAN_STATUS_OK && walk->cut != NULL) {
        status = scan_deferred_cut_run(walk->cut, driver, &checkpoint, &run);
    } else if (status == SCAN_STATUS_OK && walk->erase_cut) {
        status = scan_run_deferred_erase_case_watched(
            target, config, walk->plan, cut_operation_index, limits->max_value_changes, driver,
            &checkpoint, explore_operation_watch(walk, &operation_watch), &run);
    } else if (status == SCAN_STATUS_OK) {
        status = scan_run_deferred_case_watched(
            target, config, walk->plan, cut_operation_index, limits->max_value_changes, driver,
            &checkpoint, explore_operation_watch(walk, &operation_watch), &run);
    }
    if (status == SCAN_STATUS_OK && walk->status != SCAN_STATUS_OK) {
        status = walk->status;
    }
    if (status == SCAN_STATUS_OK) {
        status = explore_account_run(result, walk, &run, driver);
    }
    if (status == SCAN_STATUS_OK) {
        explore_report_outcome(walk, result->run_count, walk->pruned,
                               walk->pruned ? NULL : run.violation_rule);
        status = explore_end_run(walk, result->run_count, driver);
    }
    if (status == SCAN_STATUS_OK) {
        status = explore_successor(driver, next_out, next_count_out, done_out);
    }
    choice_driver_destroy(driver);
    return status;
}

/* Runs the sequences of the walk in depth-first order until the walk is done, reaches the run limit
 * or fails. Marks `result_out` complete when the walk is done. */
static enum scan_status
explore_walk_sequences(const struct scan_target *target, const struct scan_config *config,
                       uint64_t cut_operation_index, const struct explore_limits *limits,
                       struct explore_walk *walk, struct explore_case_result *result_out)
{
    uint32_t *prefix = NULL;
    size_t prefix_count = 0U;
    enum scan_status status = SCAN_STATUS_OK;
    while (status == SCAN_STATUS_OK) {
        uint32_t *next = NULL;
        size_t next_count = 0U;
        bool done = false;
        status = explore_run_sequence(target, config, cut_operation_index, limits, walk, prefix,
                                      prefix_count, result_out, &next, &next_count, &done);
        free(prefix);
        prefix = next;
        prefix_count = next_count;
        if (status == SCAN_STATUS_OK) {
            status = explore_report_progress(walk, result_out);
        }
        if (status != SCAN_STATUS_OK) {
            break;
        }
        if (done) {
            result_out->complete = true;
            break;
        }
        if (result_out->run_count >= limits->max_runs_per_case) {
            break;
        }
    }
    free(prefix);
    return status;
}

void explore_case_result_destroy(struct explore_case_result *result)
{
    if (result == NULL) {
        return;
    }
    free(result->violation_choices);
    result->violation_choices = NULL;
    result->violation_choice_count = 0U;
}

/* Returns the configuration of the deferred cases of an exploration: `config` with the four
 * switches and bounds of `limits`, which the exploration's records state. */
static struct scan_config explore_deferred_config(const struct scan_config *config,
                                                  const struct explore_limits *limits)
{
    struct scan_config deferred = *config;
    deferred.program_settles_unstable_bits = limits->program_settles_unstable_bits;
    deferred.max_mixed_bytes = limits->max_mixed_bytes;
    deferred.max_erase_deviations = limits->max_erase_deviations;
    deferred.hold_reads_until_released = limits->hold_reads_until_released;
    return deferred;
}

enum scan_status explore_case(const struct scan_target *target, const struct scan_config *config,
                              uint64_t cut_operation_index, const struct explore_limits *limits,
                              struct explore_case_result *result_out)
{
    if (result_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct explore_case_result){0};
    struct scan_preload_plan plan = {false, 0U};
    const enum scan_status plan_status = scan_plan_preload(target, config, &plan);
    if (plan_status != SCAN_STATUS_OK) {
        return plan_status;
    }
    return explore_case_watched(target, config, &plan, cut_operation_index, limits, NULL,
                                result_out);
}

/* Explores the case of the cut at `cut_operation_index`, which is an interrupted erase when
 * `erase_cut` is set, as explore_case_watched and explore_erase_case_watched describe. The case
 * reports its progress to `where` when that is not NULL. */
static enum scan_status
explore_case_of_cut(const struct scan_target *target, const struct scan_config *config,
                    const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                    const struct explore_limits *limits, const struct explore_run_watch *watch,
                    bool erase_cut, const struct explore_case_progress *where,
                    struct explore_case_result *result_out)
{
    if (result_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct explore_case_result){0};
    if (target == NULL || config == NULL || plan == NULL || limits == NULL ||
        limits->max_runs_per_case == 0U || !plan->reached || !explore_watch_is_complete(watch)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }

    const struct scan_config deferred_config = explore_deferred_config(config, limits);
    struct explore_walk walk = {.prune_states = limits->prune_states,
                                .plan = plan,
                                .watch = watch,
                                .where = where,
                                .erase_cut = erase_cut,
                                .status = SCAN_STATUS_OK};
    enum scan_status status = explore_state_set_create(&walk.states);
    if (status == SCAN_STATUS_OK && watch == NULL && !erase_cut) {
        status = scan_deferred_cut_create(target, &deferred_config, plan, cut_operation_index,
                                          limits->max_value_changes, &walk.cut);
    }
    if (status == SCAN_STATUS_OK) {
        status = explore_walk_sequences(target, &deferred_config, cut_operation_index, limits,
                                        &walk, result_out);
    }
    if (status == SCAN_STATUS_OK) {
        result_out->state_count = explore_state_set_count(walk.states);
    }
    scan_deferred_cut_destroy(walk.cut);
    free(walk.passed_choices);
    explore_state_set_destroy(walk.states);
    if (status != SCAN_STATUS_OK) {
        explore_case_result_destroy(result_out);
        *result_out = (struct explore_case_result){0};
    }
    return status;
}

enum scan_status
explore_case_watched(const struct scan_target *target, const struct scan_config *config,
                     const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                     const struct explore_limits *limits, const struct explore_run_watch *watch,
                     struct explore_case_result *result_out)
{
    return explore_case_of_cut(target, config, plan, cut_operation_index, limits, watch, false,
                               NULL, result_out);
}

enum scan_status explore_erase_case_watched(const struct scan_target *target,
                                            const struct scan_config *config,
                                            const struct scan_preload_plan *plan,
                                            uint64_t cut_operation_index,
                                            const struct explore_limits *limits,
                                            const struct explore_run_watch *watch,
                                            struct explore_case_result *result_out)
{
    return explore_case_of_cut(target, config, plan, cut_operation_index, limits, watch, true, NULL,
                               result_out);
}

enum scan_status explore_case_reporting(const struct scan_target *target,
                                        const struct scan_config *config,
                                        const struct scan_preload_plan *plan,
                                        uint64_t cut_operation_index,
                                        const struct explore_limits *limits, bool erase_cut,
                                        const struct explore_case_progress *where,
                                        struct explore_case_result *result_out)
{
    return explore_case_of_cut(target, config, plan, cut_operation_index, limits, NULL, erase_cut,
                               where, result_out);
}
