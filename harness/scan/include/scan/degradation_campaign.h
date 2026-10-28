#ifndef SCAN_DEGRADATION_CAMPAIGN_H
#define SCAN_DEGRADATION_CAMPAIGN_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <scan/degradation_case.h>
#include <scan/scan.h>
#include <scan/target.h>

/* One degradation_result record: the run of the degradation case at one program operation, with
 * the identity of its campaign. */
struct scan_degradation_record {
    /* Adapter identifier, such as "littlefs". NUL-terminated UTF-8. */
    const char *library;
    uint64_t workload_seed;
    uint64_t cut_operation_index;
    /* The value that every read of an unstable byte observes before the checkpoint: 0 in run A and
     * 1 in run B. */
    uint32_t read_value;
    bool retry_interrupted_update;
    bool preload_before_update;
    const struct scan_deferred_result *result;
};

/* Writes one degradation_result record as a JSON Lines v1 line, followed by LF, to `stream`. The
 * caller owns and flushes the stream. Invalid records write no bytes. Returns INVALID_ARGUMENT for
 * a NULL input, a zero cut index, a read value of 2 or more, a missing library, and a result
 * without details; NO_MEMORY, COUNTER_OVERFLOW, or IO_ERROR otherwise. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_degradation_record_write(FILE *stream, const struct scan_degradation_record *record);

/* The totals of a degradation campaign. `violation_count` is the number of runs that violated an
 * oracle rule. `preload_not_reached` is set when the plan of a preloaded campaign is not reached;
 * the campaign then writes no records. */
struct scan_degradation_summary {
    uint64_t record_count;
    uint64_t violation_count;
    bool preload_not_reached;
};

/* Runs the degradation case of every program operation of the update of `config`, in order, with
 * the read values 0 and 1, and writes one degradation_result record for each run to `stream`. The
 * caller owns and flushes the stream. Stores the totals in `summary_out`, also when it fails
 * after some records. Returns INVALID_ARGUMENT for NULL arguments, for a geometry the target does
 * not support, and for a configuration that chooses the completed units; NO_MEMORY, DEVICE_ERROR,
 * IO_ERROR, or COUNTER_OVERFLOW when a run or a write fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_degradation_campaign(const struct scan_target *target, const struct scan_config *config,
                              FILE *stream, struct scan_degradation_summary *summary_out);

#endif
