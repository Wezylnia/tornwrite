#ifndef EXPLORE_EXPLORE_H
#define EXPLORE_EXPLORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <flashsim/trace.h>
#include <scan/scan.h>
#include <scan/target.h>

#if defined(__GNUC__) || defined(__clang__)
#define EXPLORE_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define EXPLORE_WARN_UNUSED_RESULT
#endif

/* The bounds of one exploration. */
struct explore_limits {
    /* The number of value changes that the device may make over a run, counted over all its
     * unstable bytes together. */
    uint32_t max_value_changes;
    /* The number of runs that one case may make before it stops. Must be at least one. */
    uint64_t max_runs_per_case;
    /* Stops a run at a checkpoint state that an earlier run reached with other choices before the
     * checkpoint. A run that continues that state runs to its end. */
    bool prune_states;
    /* True when a completed program settles the unstable bits it reaches, as the device's profile
     * does (docs/fault-model.md). */
    bool program_settles_unstable_bits;
    /* The number of deferred bytes that may take a mixed outcome in resolution at first access. */
    uint32_t max_mixed_bytes;
    /* The number of interrupted erases that may deviate from their base value. */
    uint32_t max_erase_deviations;
    /* True when the device holds the values of its reads until a library instance mounts. */
    bool hold_reads_until_released;
};

/* The outcome of one explored case. `violation_rule` and `details` are the static strings of the
 * first violating run; both are NULL when no run violated a rule. `violation_choices` holds the
 * choices of that run, and it is owned by the result until explore_case_result_destroy. */
struct explore_case_result {
    uint64_t run_count;
    uint64_t pruned_run_count;
    uint64_t state_count;
    uint64_t violating_run_count;
    /* One-based number of the first violating run; zero when no run violated a rule. */
    uint64_t first_violation_run;
    /* True when the exploration ended before the run limit. */
    bool complete;
    const char *violation_rule;
    const char *details;
    uint32_t *violation_choices;
    size_t violation_choice_count;
};

/* Observes the runs of an exploration. Before each run, `begin_run` receives the run's one-based
 * number; `operation` receives each flash operation of that run, as the operation watch of a
 * deferred run reports it; after the run, `end_run` receives the run's number and the choices that
 * the run took, which live only for the call. A pruned run is a run; a run that fails gets no
 * `end_run` call. A status other than OK from
 * `begin_run` or `end_run` stops the exploration with that status. When `run_outcome` is not NULL,
 * it receives each run after the run ends, before `end_run`: the run's number, whether the run was
 * pruned, and the oracle rule that the run violated, or NULL. A pruned run violates no rule, and a
 * run with a rule is one that the explore result counts as violating. */
struct explore_run_watch {
    enum scan_status (*begin_run)(void *context, uint64_t run_number);
    void (*operation)(void *context, const struct fsim_device *device, uint64_t operation_index,
                      enum fsim_trace_operation operation, uint64_t address_bytes,
                      uint64_t length_bytes, uint32_t instance);
    enum scan_status (*end_run)(void *context, uint64_t run_number, const uint32_t *choices,
                                size_t choice_count);
    void (*run_outcome)(void *context, uint64_t run_number, bool pruned,
                        const char *violation_rule);
    void *context;
};

/* The totals of a campaign over all its cases. */
struct explore_summary {
    uint64_t record_count;
    uint64_t run_count;
    uint64_t pruned_run_count;
    uint64_t violating_run_count;
    /* Set when a preloaded campaign's plan is not reached; the campaign then writes no records. */
    bool preload_not_reached;
};

/* Writes in `*next_values_out` the depth-first successor of the choice sequence `values`, whose
 * bounds are `bounds`. The successor keeps the values before the last index whose value can grow
 * and ends with that value plus one, and `*count_out` is its length. When no value can grow, the
 * exploration of the case is done: `*done_out` is true and `*count_out` is zero. `capacity` is the
 * number of values that `values_out` holds, and must be at least `count`. Returns INVALID_ARGUMENT
 * for a NULL array that `count` needs, a NULL output, or a capacity below `count`. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_next_sequence(const uint32_t *values, const uint32_t *bounds, size_t count,
                      uint32_t *values_out, size_t capacity, size_t *count_out, bool *done_out);

/* Explores the choice tree of the torn-program case at `cut_operation_index`. Each run is
 * scan_run_deferred_case with a prefix driver; the runs follow the depth-first order of
 * explore_next_sequence. With `prune_states`, a run that reaches a checkpoint state an earlier run
 * reached with other choices before the checkpoint stops there and counts as pruned. A run that
 * continues that state runs to its end. Stores the outcome in `result_out`, which the caller
 * releases with explore_case_result_destroy. The preload plan of `config` is found first, as
 * scan_plan_preload gives it. Returns INVALID_ARGUMENT for NULL arguments, for a zero run limit,
 * for an index that is not a program operation of the update, and for a preload whose plan is not
 * reached; NO_MEMORY or DEVICE_ERROR when a run fails. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status explore_case(const struct scan_target *target,
                                                         const struct scan_config *config,
                                                         uint64_t cut_operation_index,
                                                         const struct explore_limits *limits,
                                                         struct explore_case_result *result_out);

/* Explores like explore_case, with the preload plan `plan` of `config`, which scan_plan_preload
 * gives, and reports each run to `watch` as struct explore_run_watch describes; a NULL `watch`
 * reports nothing. A caller that explores many cases finds the plan once and passes it to each.
 * `plan` is ignored without a preload. Returns INVALID_ARGUMENT for NULL arguments, for a zero run
 * limit, for a plan that is not reached and for a watch with a NULL function, before any run; for
 * an index that is not a program operation of the update, before any run when no watch is given and
 * in the first run when one is; NO_MEMORY or DEVICE_ERROR when a run fails; and the status of
 * `begin_run` or `end_run` when that status is not OK. On any failure the result is cleared.
 * Without a watch, the runs of the case share one cut state, which the walk creates once, so the
 * flash before the cut is formatted and updated once for the case. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_case_watched(const struct scan_target *target, const struct scan_config *config,
                     const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                     const struct explore_limits *limits, const struct explore_run_watch *watch,
                     struct explore_case_result *result_out);

/* Explores like explore_case_watched, for the interrupted erase at the one-based operation
 * `cut_operation_index`, which must be an erase operation of the update. Each run is
 * scan_run_deferred_erase_case_watched, so the walk covers the base and the outcome draws of the
 * torn erase and the deferred bytes of its sector. An erase is not captured, so the runs of a case
 * without a watch share no cut state. An index that is not an erase operation is refused in the
 * first run, with the status of that run. Returns the statuses of explore_case_watched. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_erase_case_watched(const struct scan_target *target, const struct scan_config *config,
                           const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                           const struct explore_limits *limits,
                           const struct explore_run_watch *watch,
                           struct explore_case_result *result_out);

/* Releases the choices of a case result. Accepts a result whose choices are NULL. */
void explore_case_result_destroy(struct explore_case_result *result);

/* Explores every program operation of the update in order, and writes one explore_result record per
 * case to `stream`. With the preload on and a plan that is not reached, it writes no records and
 * sets `preload_not_reached`. Stores the totals in `summary_out`. Returns INVALID_ARGUMENT for NULL
 * arguments, and the errors of explore_case and explore_record_write otherwise. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_run_campaign(const struct scan_target *target, const struct scan_config *config,
                     const struct explore_limits *limits, FILE *stream,
                     struct explore_summary *summary_out);

/* Explores every erase operation of the update in order, as explore_run_campaign explores the
 * program operations, and writes one explore_result record per case with the cut kind `erase`.
 * Returns the statuses of explore_run_campaign. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_run_erase_campaign(const struct scan_target *target, const struct scan_config *config,
                           const struct explore_limits *limits, FILE *stream,
                           struct explore_summary *summary_out);

/* Explores every program operation of the update, as explore_run_campaign does, under the preload
 * plan `plan` of `config` in place of the plan that scan_plan_preload searches for. A caller that
 * explores several campaigns of one family finds the plan once and passes it to each. A plan that
 * is not reached writes no records and sets `preload_not_reached`. Returns INVALID_ARGUMENT for
 * NULL arguments, and the errors of explore_run_campaign otherwise. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_run_campaign_with_plan(const struct scan_target *target, const struct scan_config *config,
                               const struct scan_preload_plan *plan,
                               const struct explore_limits *limits, FILE *stream,
                               struct explore_summary *summary_out);

/* Explores every erase operation of the update under the plan `plan`, as
 * explore_run_campaign_with_plan explores the program operations. Returns the statuses of
 * explore_run_campaign_with_plan. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status explore_run_erase_campaign_with_plan(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, const struct explore_limits *limits, FILE *stream,
    struct explore_summary *summary_out);

/* Where a campaign reports how far it is. It reports in two ways, and at least one is given.
 *
 * `stream`: the campaign writes one line to it after every `interval_runs`-th run of a case,
 * counting the runs of that case, and one line when each case ends. The line is
 *   case=<n> cases=<count> cut=<operation index> runs=<runs so far> violating_runs=<violating runs
 *   so far> ended=<0 or 1>
 * on one line, where `n` is the one-based number of the case among the `count` cases of the
 * campaign, `cut` is the index of the flash operation that the case cuts, the two counts are those
 * of the case up to that point, and `ended` is 1 on the line that follows the last run of the case.
 * The campaign flushes the stream after each line.
 *
 * `status_path`: the path of a file that the campaign rewrites after every run of every case with
 * the line
 *   case=<n> cases=<count> cut=<operation index> runs=<runs so far> violating_runs=<violating runs
 *   so far> total_runs=<runs of the campaign so far>
 * on one line, where the first five fields are those of the progress line and `total_runs` counts
 * the runs of all the cases up to and including this run. The campaign writes the line to the file
 * `<status_path>.tmp` and renames that file over `status_path`, so a reader sees one whole line,
 * and the line replaces the one before it. The file's modification time moves after every run, so a
 * run that does not end shows as a file that stops changing. A campaign with no case writes no
 * status file.
 *
 * The campaign reads no clock: the time of a line is the time that the file shows. `interval_runs`
 * must be at least one; it spaces the lines of `stream` and does not affect the status file. */
struct explore_progress {
    FILE *stream;
    uint64_t interval_runs;
    const char *status_path;
};

/* Explores every program operation of the update, or every erase operation when `erase_cut` is set,
 * in order, and writes one explore_result record per case to `stream`, as explore_run_campaign and
 * explore_run_erase_campaign do. The campaign writes each record to `stream` and flushes it when
 * the case ends, so the file of a long campaign holds the records of the cases that ended. The
 * preload plan is `plan` when it is not NULL, as explore_run_campaign_with_plan uses it, and the
 * plan that scan_plan_preload searches for `config` otherwise. A NULL `progress` reports nothing;
 * otherwise the campaign reports to it as struct explore_progress describes, and it never changes
 * the records. Returns INVALID_ARGUMENT for a NULL target, configuration, limits, stream or
 * summary, for a progress with neither a stream nor a status path, with an empty status path or
 * with a zero interval, NO_MEMORY when the name of the temporary status file cannot be allocated,
 * and IO_ERROR when a record, a progress line or the status file cannot be written or flushed;
 * otherwise the statuses of explore_run_campaign. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status explore_run_campaign_with_progress(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, const struct explore_limits *limits, bool erase_cut,
    const struct explore_progress *progress, FILE *stream, struct explore_summary *summary_out);

#endif
