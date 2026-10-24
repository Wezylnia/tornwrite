#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <jsonl/jsonl.h>
#include <scan/workload_sample.h>

/* The record schema version of docs/record-schema.md. */
#define WORKLOAD_RECORD_SCHEMA_VERSION 1U

static const char *workload_fault_name(enum scan_fault_model fault_model)
{
    switch (fault_model) {
    case SCAN_FAULT_CLEAN_CUT:
        return "clean_cut";
    case SCAN_FAULT_TORN_PROGRAM:
        return "torn_program";
    case SCAN_FAULT_TORN_ERASE:
        return "torn_erase";
    case SCAN_FAULT_WEAK_SECTOR:
    case SCAN_FAULT_INVALID:
    default:
        return NULL;
    }
}

static const char *workload_step_name(enum scan_workload_step step)
{
    switch (step) {
    case SCAN_WORKLOAD_STEP_GET:
        return "get";
    case SCAN_WORKLOAD_STEP_PUT:
        return "put";
    case SCAN_WORKLOAD_STEP_DELETE:
        return "delete";
    case SCAN_WORKLOAD_STEP_RESTART:
        return "restart";
    case SCAN_WORKLOAD_STEP_INVALID:
    default:
        return NULL;
    }
}

static bool workload_record_is_valid(const struct scan_workload_record *record)
{
    if (record == NULL || record->library == NULL || record->outcome == NULL) {
        return false;
    }
    const struct scan_workload_outcome *outcome = record->outcome;
    return outcome->details != NULL && outcome->cut_operation_index > 0U &&
           outcome->interrupted_operation > 0U &&
           workload_fault_name(outcome->fault_model) != NULL &&
           workload_step_name(outcome->interrupted_step) != NULL &&
           (outcome->choice_count == 0U || outcome->choices != NULL);
}

/* Maps a builder status to the scan status with the same meaning. */
static enum scan_status workload_status_from_jsonl(enum jsonl_status status)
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
    default:
        return SCAN_STATUS_IO_ERROR;
    }
}

/* Puts the fields that identify the run: library, seed and workload. */
static enum jsonl_status workload_put_run(struct jsonl_record *json,
                                          const struct scan_workload_record *record)
{
    enum jsonl_status status =
        jsonl_put_uint(json, "schema_version", WORKLOAD_RECORD_SCHEMA_VERSION);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "workload_sample_result");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", record->library);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "workload_seed", record->workload_seed);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "key_count", record->key_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_count", record->operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "restart_interval", record->restart_interval);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "sample_index", record->sample_index);
    }
    return status;
}

/* Puts the fields of the cut. */
static enum jsonl_status workload_put_cut(struct jsonl_record *json,
                                          const struct scan_workload_outcome *outcome)
{
    enum jsonl_status status =
        jsonl_put_uint(json, "cut_operation_index", outcome->cut_operation_index);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "fault_model", workload_fault_name(outcome->fault_model));
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "interrupted_operation", outcome->interrupted_operation);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "interrupted_step",
                                  workload_step_name(outcome->interrupted_step));
    }
    return status;
}

/* Puts the fields of the outcome: the choices, the rule and the details. */
static enum jsonl_status workload_put_outcome(struct jsonl_record *json,
                                              const struct scan_workload_outcome *outcome)
{
    enum jsonl_status status = jsonl_key(json, "choice_sequence");
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (size_t index = 0U; status == JSONL_STATUS_OK && index < outcome->choice_count; ++index) {
        status = jsonl_add_uint(json, outcome->choices[index]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_array(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = outcome->rule == NULL ? jsonl_put_null(json, "violation_rule")
                                       : jsonl_put_string(json, "violation_rule", outcome->rule);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "details", outcome->details);
    }
    return status;
}

enum scan_status scan_workload_record_write(FILE *stream, const struct scan_workload_record *record)
{
    struct jsonl_record *json = NULL;

    if (stream == NULL || !workload_record_is_valid(record)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = workload_put_run(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = workload_put_cut(json, record->outcome);
    }
    if (status == JSONL_STATUS_OK) {
        status = workload_put_outcome(json, record->outcome);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return workload_status_from_jsonl(status);
}
