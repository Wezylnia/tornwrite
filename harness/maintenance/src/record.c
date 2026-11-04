#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <jsonl/jsonl.h>
#include <maintenance/record.h>

/* The record schema version of docs/record-schema.md. */
/* Version 1 is the record of a run without a preload. Version 2 adds preload_key_count and is the
 * version of a record of a run with a preload. */
#define MAINTENANCE_RECORD_SCHEMA_VERSION         1U
#define MAINTENANCE_RECORD_PRELOAD_SCHEMA_VERSION 2U

/* The text of a run that violated no rule and gave no explanation of its own. */
#define MAINTENANCE_NO_VIOLATION_DETAILS "no oracle rule was violated"

/* The names of the operation kinds in the counts and the weights, in the order of
 * enum wl_operation_kind. */
static const char *const maintenance_kind_names[WL_OPERATION_KIND_COUNT] = {"get",
                                                                            "put",
                                                                            "delete",
                                                                            "restart",
                                                                            "collect",
                                                                            "snapshot_check",
                                                                            "transaction_begin",
                                                                            "transaction_commit",
                                                                            "transaction_abort"};

static const char *maintenance_fault_name(enum maintenance_fault_model fault_model)
{
    switch (fault_model) {
    case MAINTENANCE_FAULT_NONE:
        return "none";
    case MAINTENANCE_FAULT_CLEAN_CUT:
        return "clean_cut";
    case MAINTENANCE_FAULT_TORN_PROGRAM:
        return "torn_program";
    case MAINTENANCE_FAULT_TORN_ERASE:
        return "torn_erase";
    default:
        return NULL;
    }
}

/* Reports whether the cut fields agree with the fault model: an uninterrupted run has no cut and no
 * choices, and a sampled one has a cut index and an interrupted operation. */
static bool maintenance_cut_is_valid(const struct maintenance_record *record)
{
    if (record->fault_model == MAINTENANCE_FAULT_NONE) {
        return record->cut_operation_index == 0U && record->interrupted_operation == 0U &&
               record->choice_count == 0U;
    }
    return record->cut_operation_index > 0U && record->interrupted_operation > 0U;
}

static bool maintenance_record_is_valid(const struct maintenance_record *record)
{
    if (record == NULL || record->config == NULL || record->summary == NULL) {
        return false;
    }
    const struct maintenance_violation *violation = &record->violation;
    return maintenance_cut_is_valid(record) &&
           (record->choice_count == 0U || record->choices != NULL) &&
           (violation->rule != NULL || violation->operation == 0U) &&
           (violation->rule == NULL || violation->details != NULL);
}

static enum maintenance_status maintenance_status_from_jsonl(enum jsonl_status status)
{
    switch (status) {
    case JSONL_STATUS_OK:
        return MAINTENANCE_STATUS_OK;
    case JSONL_STATUS_INVALID_ARGUMENT:
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    case JSONL_STATUS_NO_MEMORY:
        return MAINTENANCE_STATUS_NO_MEMORY;
    case JSONL_STATUS_COUNTER_OVERFLOW:
        return MAINTENANCE_STATUS_COUNTER_OVERFLOW;
    case JSONL_STATUS_IO_ERROR:
    default:
        return MAINTENANCE_STATUS_IO_ERROR;
    }
}

/* Puts `key` and an object with one count for each operation kind. */
static enum jsonl_status maintenance_put_counts(struct jsonl_record *json, const char *key,
                                                const uint64_t counts[WL_OPERATION_KIND_COUNT])
{
    enum jsonl_status status = jsonl_key(json, key);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    for (size_t kind = 0U; status == JSONL_STATUS_OK && kind < WL_OPERATION_KIND_COUNT; ++kind) {
        status = jsonl_put_uint(json, maintenance_kind_names[kind], counts[kind]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

/* Puts the four fields of the flash geometry, which a replay needs. */
static enum jsonl_status maintenance_put_geometry(struct jsonl_record *json,
                                                  const struct fsim_geometry *geometry)
{
    enum jsonl_status status =
        jsonl_put_uint(json, "sector_size_bytes", geometry->sector_size_bytes);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "sector_count", geometry->sector_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "read_unit_bytes", geometry->read_unit_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "program_unit_bytes", geometry->program_unit_bytes);
    }
    return status;
}

/* Puts the fields that identify the run: library, flash, workload and mix. */
static enum jsonl_status maintenance_put_run(struct jsonl_record *json,
                                             const struct maintenance_record *record)
{
    uint64_t weights[WL_OPERATION_KIND_COUNT];
    enum jsonl_status status = jsonl_put_uint(json, "schema_version",
                                              record->config->preload_key_count > 0U
                                                  ? MAINTENANCE_RECORD_PRELOAD_SCHEMA_VERSION
                                                  : MAINTENANCE_RECORD_SCHEMA_VERSION);

    for (size_t kind = 0U; kind < WL_OPERATION_KIND_COUNT; ++kind) {
        weights[kind] = record->config->mix.weights[kind];
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "maintenance_result");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", record->library);
    }
    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_geometry(json, &record->config->geometry);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "workload_seed", record->config->workload_seed);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "key_count", record->config->key_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_count", record->config->operation_count);
    }
    if (status == JSONL_STATUS_OK && record->config->preload_key_count > 0U) {
        status = jsonl_put_uint(json, "preload_key_count", record->config->preload_key_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_counts(json, "weights", weights);
    }
    return status;
}

/* Puts the counts of the uninterrupted run. */
static enum jsonl_status maintenance_put_summary(struct jsonl_record *json,
                                                 const struct maintenance_summary *summary)
{
    enum jsonl_status status =
        maintenance_put_counts(json, "executed_count", summary->executed_count);

    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_counts(json, "skipped_count", summary->skipped_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "refused_put_count", summary->refused_put_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "refused_commit_count", summary->refused_commit_count);
    }
    return status;
}

/* Puts `key` and a count, or null for 0, which no one-based index or operation number is. */
static enum jsonl_status maintenance_put_number_or_null(struct jsonl_record *json, const char *key,
                                                        uint64_t value)
{
    return value == 0U ? jsonl_put_null(json, key) : jsonl_put_uint(json, key, value);
}

/* Puts the fields of the cut: the fault model, the cut, the interrupted operation and the choices.
 */
static enum jsonl_status maintenance_put_cut(struct jsonl_record *json,
                                             const struct maintenance_record *record)
{
    enum jsonl_status status =
        jsonl_put_string(json, "fault_model", maintenance_fault_name(record->fault_model));

    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_number_or_null(json, "cut_operation_index",
                                                record->cut_operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_number_or_null(json, "interrupted_operation",
                                                record->interrupted_operation);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_key(json, "choice_sequence");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (size_t index = 0U; status == JSONL_STATUS_OK && index < record->choice_count; ++index) {
        status = jsonl_add_uint(json, record->choices[index]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_array(json);
    }
    return status;
}

/* Puts the outcome: the violated rule, the operation whose check failed, and the details. */
static enum jsonl_status maintenance_put_outcome(struct jsonl_record *json,
                                                 const struct maintenance_violation *violation)
{
    enum jsonl_status status = violation->rule == NULL
                                   ? jsonl_put_null(json, "violation_rule")
                                   : jsonl_put_string(json, "violation_rule", violation->rule);

    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_number_or_null(json, "violation_operation", violation->operation);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "details",
                                  violation->details != NULL ? violation->details
                                                             : MAINTENANCE_NO_VIOLATION_DETAILS);
    }
    return status;
}

enum maintenance_status maintenance_record_write(FILE *stream,
                                                 const struct maintenance_record *record)
{
    struct jsonl_record *json = NULL;

    if (!maintenance_record_is_valid(record)) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_run(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_summary(json, record->summary);
    }
    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_cut(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = maintenance_put_outcome(json, &record->violation);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return maintenance_status_from_jsonl(status);
}
