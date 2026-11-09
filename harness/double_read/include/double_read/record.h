#ifndef DOUBLE_READ_RECORD_H
#define DOUBLE_READ_RECORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <double_read/double_read.h>

/* The deferred run, or the case, that a record names. `library` is the scan target's name.
 * `choices` holds `choice_count` choices and may be NULL when the count is 0: the choices of the
 * run of a double_read_event record, and of the first run of a double_read_site record. */
struct double_read_run {
    const char *library;
    uint64_t workload_seed;
    uint64_t cut_operation_index;
    uint32_t max_value_changes;
    bool retry_interrupted_update;
    bool preload_before_update;
    bool choose_completed_units;
    const uint32_t *choices;
    size_t choice_count;
};

/* The call stack of an event: `offsets` holds `count` return addresses, innermost first, each as
 * its offset from the start of the executable's image. `offsets` may be NULL when the count is 0.
 */
struct double_read_call_stack {
    const uint64_t *offsets;
    size_t count;
};

/* The events of one kind with one call stack over the runs of a case: their number, the number of
 * runs with one at least, the one-based number of the first such run, and the first event of that
 * run. */
struct double_read_site {
    enum double_read_event_kind kind;
    struct double_read_call_stack stack;
    uint64_t event_count;
    uint64_t run_count;
    uint64_t first_run;
    struct double_read_event first_event;
};

/* Returns the record name of `kind`, such as "read_again_by_one_instance", or NULL for a value that
 * is not a kind. */
const char *double_read_event_name(enum double_read_event_kind kind);

/* Writes one double_read_event record of docs/record-schema.md, followed by LF, to `stream`: the
 * run, the event and its call stack. The caller owns and flushes `stream`. Returns
 * INVALID_ARGUMENT, writing nothing, for a NULL argument or library, a cut index of 0, choices or
 * offsets missing for their count, and a kind that is not one; NO_MEMORY and COUNTER_OVERFLOW from
 * the record builder, also writing nothing; IO_ERROR when the stream rejects the bytes, which may
 * leave the start of the line in it. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_write_event(FILE *stream, const struct double_read_run *run,
                        const struct double_read_event *event,
                        const struct double_read_call_stack *stack);

/* Writes one double_read_site record, followed by LF, to `stream`: the case of `run`, whose choices
 * are those of the site's first run, and the site. Returns INVALID_ARGUMENT, writing nothing, for
 * the invalid runs of double_read_write_event, a NULL site, a kind that is not one, offsets missing
 * for their count, a run count or first run of 0, fewer events than runs, and a first event of
 * another kind; the other statuses of double_read_write_event otherwise. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_write_site(FILE *stream, const struct double_read_run *run,
                       const struct double_read_site *site);

/* The outcome of one run of a case, for a double_read_run_result record: its one-based number,
 * whether it was pruned, the oracle rule it violated or NULL, and the one-based numbers of the
 * case's site records that hold an event of the run, in ascending order. `site_numbers` may be NULL
 * when `site_count` is 0. */
struct double_read_run_result {
    uint64_t run_number;
    bool pruned;
    const char *violation_rule;
    const uint64_t *site_numbers;
    size_t site_count;
};

/* Writes one double_read_run_result record, followed by LF, to `stream`: the case of `run`, and the
 * outcome of one of its runs. Returns INVALID_ARGUMENT, writing nothing, for the invalid runs of
 * double_read_write_event, a NULL result, a run number of 0, site numbers missing for their count,
 * a site number of 0, site numbers that are not strictly ascending, and a pruned run with a
 * violation rule, as a pruned run violates no rule; the other statuses of double_read_write_event
 * otherwise. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_write_run_result(FILE *stream, const struct double_read_run *run,
                             const struct double_read_run_result *result);

#endif
