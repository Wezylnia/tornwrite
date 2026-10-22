#ifndef EXPLORE_EXPLORE_H
#define EXPLORE_EXPLORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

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
 * for
 * an index that is not a program operation of the update, and for a preload whose plan is not
 * reached; NO_MEMORY or DEVICE_ERROR when a run fails. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status explore_case(const struct scan_target *target,
                                                         const struct scan_config *config,
                                                         uint64_t cut_operation_index,
                                                         const struct explore_limits *limits,
                                                         struct explore_case_result *result_out);

/* Explores like explore_case, with the preload plan `plan` of `config`, which scan_plan_preload
 * gives. A caller that explores many cases finds the plan once and passes it to each. `plan` is
 * ignored without a preload. Returns INVALID_ARGUMENT for NULL arguments, for a zero run limit, for
 * an index that is not a program operation of the update, and for a plan that is not reached. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_case_planned(const struct scan_target *target, const struct scan_config *config,
                     const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                     const struct explore_limits *limits, struct explore_case_result *result_out);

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

#endif
