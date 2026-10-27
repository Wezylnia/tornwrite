#ifndef DOUBLE_READ_SCAN_DOUBLE_READ_SCAN_H
#define DOUBLE_READ_SCAN_DOUBLE_READ_SCAN_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <double_read/double_read.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>

/* The number of events of each kind, indexed by enum double_read_event_kind. */
struct double_read_scan_counts {
    uint64_t events[DOUBLE_READ_EVENT_KIND_COUNT];
};

/* Runs the deferred case of `config` at the program operation `cut_operation_index` once, with
 * `max_value_changes` and a replay driver of the `choice_count` choices of `choices`, and the
 * double-read checker on every flash operation of the run. After the run, writes to `stream` one
 * double_read_event record per event, in the order of the events, each with the call stack at the
 * event and the choices that the run took, and stores the number of events of each kind in
 * `counts_out` and the outcome of the run in `result_out`. A run that exhausts its choices is a
 * completed run: its records hold the choices it took. The preload plan of `config` is found first,
 * as scan_plan_preload gives it. Returns INVALID_ARGUMENT for NULL arguments, choices missing for
 * their count, an index that is not a program operation of the update and a preload whose plan is
 * not reached; NO_MEMORY, DEVICE_ERROR and IO_ERROR when the run or the checker fails; IO_ERROR,
 * NO_MEMORY and COUNTER_OVERFLOW when a record fails. On failure the outputs are cleared; a failed
 * run writes nothing, and a failed record leaves the records before it in `stream`. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_scan_run(const struct scan_target *target, const struct scan_config *config,
                     uint64_t cut_operation_index, uint32_t max_value_changes,
                     const uint32_t *choices, size_t choice_count, FILE *stream,
                     struct double_read_scan_counts *counts_out,
                     struct scan_deferred_result *result_out);

#endif
