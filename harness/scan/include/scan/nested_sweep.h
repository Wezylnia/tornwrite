#ifndef SCAN_NESTED_SWEEP_H
#define SCAN_NESTED_SWEEP_H

#include <stdint.h>
#include <stdio.h>

#include <scan/scan.h>
#include <scan/target.h>

/* Reports one nested case as the sweep finishes it. `cut_operation_index` is the first-level cut
 * that the case follows and `nested_cut_index` the operation of its first mount that is cut. The
 * rule and details are NULL when every check of the case passes. Their strings are static. */
typedef void (*scan_nested_case_hook)(void *context, uint64_t cut_operation_index,
                                      uint64_t nested_cut_index, const char *violation_rule,
                                      const char *details);

/* The totals of one sweep: the first-level cuts swept, the nested cases run, and the nested cases
 * that violated a rule. */
struct scan_nested_sweep_totals {
    uint64_t first_level_cuts;
    uint64_t nested_cases;
    uint64_t violations;
};

/* The summary record of one first-level cut: the number of operations of its recovery mount, which
 * is the number of nested cuts of the cut, the nested cases that ran, and those that violated a
 * rule. */
struct scan_nested_sweep_summary {
    const char *library;
    uint64_t workload_seed;
    uint64_t cut_operation_index;
    uint64_t recovery_operation_count;
    uint64_t nested_case_count;
    uint64_t violation_count;
};

/* The record of one nested case that violated a rule. */
struct scan_nested_violation {
    const char *library;
    uint64_t workload_seed;
    uint64_t cut_operation_index;
    uint64_t nested_cut_operation_index;
    const char *violation_rule;
    const char *details;
};

/* Sweeps the first-level clean cuts at the offsets `first_offset` to `last_offset` of the update of
 * `config` on `target`. Offset 1 is the first operation of the update, so the cut of offset k is at
 * the operation base + k, where base is the operation count after the preload. The update runs once
 * on one device, and each cut's state is copied from that run, so the cut's nested cases run on a
 * second device with no replay of the prefix. Each cut has one nested case for every operation of
 * its recovery mount, cut at that operation, followed by a cold restart and the state check.
 *
 * Writes one scan_nested_sweep_summary record per first-level cut, and one scan_nested_violation
 * record per nested case that violates a rule, to `stream`. `hook` receives each nested case when
 * it is not NULL. Stores the totals in `totals_out`.
 *
 * While the cold device runs, the warm instance is suspended with the target's `suspend` and bound
 * again with its `resume`, when the target has them; a target with a static binding and no
 * `suspend` cannot be swept.
 *
 * Returns INVALID_ARGUMENT for NULL arguments, an offset of 0, a last offset below the first, a
 * target with a static binding and no `suspend`, a geometry the target does not support, a
 * configuration whose preload plan is not reached, and an offset past the last operation of the
 * update. Returns NO_MEMORY, DEVICE_ERROR and IO_ERROR as the
 * scan campaigns do, and the errors of the update. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_nested_sweep(const struct scan_target *target, const struct scan_config *config,
                      uint64_t first_offset, uint64_t last_offset, FILE *stream,
                      scan_nested_case_hook hook, void *hook_context,
                      struct scan_nested_sweep_totals *totals_out);

/* Writes one scan_nested_sweep_summary record as one line of JSON Lines. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_nested_sweep_summary_write(FILE *stream, const struct scan_nested_sweep_summary *summary);

/* Writes one scan_nested_violation record as one line of JSON Lines. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_nested_violation_write(FILE *stream, const struct scan_nested_violation *violation);

#endif
