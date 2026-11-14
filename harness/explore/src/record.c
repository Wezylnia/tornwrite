#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <explore/explore.h>
#include <explore/record.h>
#include <jsonl/jsonl.h>
#include <scan/scan.h>

/* The record schema version of docs/record-schema.md. */
#define EXPLORE_RECORD_SCHEMA_VERSION 2U

/* The details of a case without a violation. */
#define EXPLORE_NO_VIOLATION_DETAILS "no explored run violated an oracle rule"

static bool explore_record_is_valid(const struct explore_record *record)
{
    const struct explore_case_result *result = record == NULL ? NULL : record->result;
    return record != NULL && record->library != NULL && record->cut_operation_index > 0U &&
           (record->cut_kind == EXPLORE_CUT_PROGRAM || record->cut_kind == EXPLORE_CUT_ERASE) &&
           result != NULL && (result->violation_rule == NULL || result->details != NULL) &&
           (result->violation_choice_count == 0U || result->violation_choices != NULL);
}

/* Maps a builder status to the scan status with the same meaning. */
static enum scan_status explore_status_from_jsonl(enum jsonl_status status)
{
    switch (status) {
    case JSONL_STATUS_OK:
        return SCAN_STATUS_OK;
    case JSONL_STATUS_INVALID_ARGUMENT:
        return SCAN_STATUS_INVALID_ARGUMENT;
    case JSONL_STATUS_NO_MEMORY:
        return SCAN_STATUS_NO_MEMORY;
    case JSONL_STATUS_COUNTER_OVERFLOW:
        return SCAN_STATUS_COUNTER_OVERFLOW;
    case JSONL_STATUS_IO_ERROR:
        break;
    }
    return SCAN_STATUS_IO_ERROR;
}

/* The record types of an exploration, indexed by retry + 2 * preload + 4 * units. The chosen units,
 * the preload and the retry each add a word to the base name, in that order. */
static const char *const explore_record_type_names[8] = {
    "explore_result",
    "explore_retry_result",
    "explore_preload_result",
    "explore_preload_retry_result",
    "explore_units_result",
    "explore_units_retry_result",
    "explore_units_preload_result",
    "explore_units_preload_retry_result",
};

const char *explore_record_type_name(bool retry, bool preload, bool units)
{
    const size_t index = (retry ? 1U : 0U) + (preload ? 2U : 0U) + (units ? 4U : 0U);
    return explore_record_type_names[index];
}

/* Writes the workload fields of the record, which name the flags of its exploration. */
static enum jsonl_status explore_put_workload(struct jsonl_record *json,
                                              const struct explore_record *record)
{
    enum jsonl_status status =
        jsonl_put_bool(json, "retry_interrupted_update", record->retry_interrupted_update);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "preload_before_update", record->preload_before_update);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "choose_completed_units", record->choose_completed_units);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "resident_keys", record->resident_keys);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "preload_collection", record->preload_collection);
    }
    return status;
}

/* Writes the four switches and bounds of the deferred cases of the record. */
static enum jsonl_status explore_put_switches(struct jsonl_record *json,
                                              const struct explore_limits *limits)
{
    enum jsonl_status status = jsonl_put_bool(json, "program_settles_unstable_bits",
                                              limits->program_settles_unstable_bits);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "max_mixed_bytes", limits->max_mixed_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "max_erase_deviations", limits->max_erase_deviations);
    }
    if (status == JSONL_STATUS_OK) {
        status =
            jsonl_put_bool(json, "hold_reads_until_released", limits->hold_reads_until_released);
    }
    return status;
}

static enum jsonl_status explore_put_identity(struct jsonl_record *json,
                                              const struct explore_record *record)
{
    enum jsonl_status status =
        jsonl_put_uint(json, "schema_version", EXPLORE_RECORD_SCHEMA_VERSION);
    if (status == JSONL_STATUS_OK) {
        const bool retry = record->retry_interrupted_update;
        status = jsonl_put_string(json, "record_type",
                                  explore_record_type_name(retry, record->preload_before_update,
                                                           record->choose_completed_units));
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", record->library);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "workload_seed", record->workload_seed);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "cut_operation_index", record->cut_operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "cut_kind",
                                  record->cut_kind == EXPLORE_CUT_ERASE ? "erase" : "program");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "max_value_changes", record->limits.max_value_changes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "max_runs_per_case", record->limits.max_runs_per_case);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "state_pruning", record->limits.prune_states);
    }
    if (status == JSONL_STATUS_OK) {
        status = explore_put_workload(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = explore_put_switches(json, &record->limits);
    }
    return status;
}

static enum jsonl_status explore_put_counts(struct jsonl_record *json,
                                            const struct explore_case_result *result)
{
    enum jsonl_status status = jsonl_put_uint(json, "run_count", result->run_count);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "pruned_run_count", result->pruned_run_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "state_count", result->state_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "violating_run_count", result->violating_run_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "first_violation_run", result->first_violation_run);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "complete", result->complete);
    }
    return status;
}

static enum jsonl_status explore_put_outcome(struct jsonl_record *json,
                                             const struct explore_case_result *result)
{
    enum jsonl_status status = JSONL_STATUS_OK;
    if (result->violation_rule == NULL) {
        status = jsonl_put_null(json, "violation_rule");
    } else {
        status = jsonl_put_string(json, "violation_rule", result->violation_rule);
    }
    if (status == JSONL_STATUS_OK) {
        const char *details =
            result->violation_rule == NULL ? EXPLORE_NO_VIOLATION_DETAILS : result->details;
        status = jsonl_put_string(json, "details", details);
    }
    return status;
}

static enum jsonl_status explore_put_choices(struct jsonl_record *json,
                                             const struct explore_case_result *result)
{
    enum jsonl_status status = jsonl_key(json, "choice_sequence");
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (size_t index = 0U; status == JSONL_STATUS_OK && index < result->violation_choice_count;
         ++index) {
        status = jsonl_add_uint(json, result->violation_choices[index]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_array(json);
    }
    return status;
}

static enum jsonl_status explore_build_record(struct jsonl_record *json,
                                              const struct explore_record *record)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = explore_put_identity(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = explore_put_counts(json, record->result);
    }
    if (status == JSONL_STATUS_OK) {
        status = explore_put_outcome(json, record->result);
    }
    if (status == JSONL_STATUS_OK) {
        status = explore_put_choices(json, record->result);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

enum scan_status explore_record_write(FILE *stream, const struct explore_record *record)
{
    if (stream == NULL || !explore_record_is_valid(record)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }

    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = explore_build_record(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return explore_status_from_jsonl(status);
}
