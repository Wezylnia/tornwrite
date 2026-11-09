#ifndef DOUBLE_READ_SCAN_SITE_TABLE_H
#define DOUBLE_READ_SCAN_SITE_TABLE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <call_stack/call_stack.h>
#include <double_read/double_read.h>
#include <double_read/record.h>

#include "run_log.h"

/* One site of a case: the events of one kind with the call stack of `frame_count` offsets in
 * `offsets`. `site` holds the kind and the counts; its stack is set when the site is written.
 * `first_choices` holds the choices of the site's first run, and `last_run` is the number of the
 * last run with an event of the site. */
struct double_read_scan_site_entry {
    struct double_read_site site;
    size_t frame_count;
    uint64_t offsets[CALL_STACK_MAX_FRAMES];
    uint32_t *first_choices;
    size_t first_choice_count;
    uint64_t last_run;
};

/* The sites of one case, in the order of their first event. A zeroed table is empty. */
struct double_read_scan_site_table {
    struct double_read_scan_site_entry *sites;
    size_t count;
    size_t capacity;
};

/* Adds the events of the run `run_number` that `log` holds to the table: an event of a kind and a
 * call stack already in the table adds to that site's event count, and to its run count once per
 * run; another event opens a site with this event as its first, and a copy of the run's
 * `choice_count` choices. Runs are added in increasing number. Returns NO_MEMORY when a site cannot
 * be stored; the sites added before it stay in the table. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_scan_sites_add_run(struct double_read_scan_site_table *table,
                               const struct double_read_scan_log *log, uint64_t run_number,
                               const uint32_t *choices, size_t choice_count);

/* Writes one double_read_site record per site, in table order, for the case of `run`, with each
 * site's first choices in place of the run's choices. Returns the statuses of
 * double_read_write_site; the records before a failing one stay in `stream`. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_scan_sites_write(const struct double_read_scan_site_table *table, FILE *stream,
                             const struct double_read_run *run);

/* Stores in `*numbers_out` the one-based numbers of the sites that hold an event of the run that
 * `log` holds, in ascending order, and their count in `*count_out`. The caller frees the array with
 * free; it is NULL when the count is 0. Returns NO_MEMORY when the array cannot be allocated, and
 * INVALID_ARGUMENT, storing nothing, when an event of the log has no site in the table. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_scan_sites_numbers_of_run(const struct double_read_scan_site_table *table,
                                      const struct double_read_scan_log *log,
                                      uint64_t **numbers_out, size_t *count_out);

/* Frees the sites of the table, which is then zeroed. */
void double_read_scan_sites_release(struct double_read_scan_site_table *table);

#endif
