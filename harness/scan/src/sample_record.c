#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <jsonl/jsonl.h>
#include <scan/sample.h>

/* The record schema version of docs/record-schema.md. */
#define SCAN_SAMPLE_RECORD_SCHEMA_VERSION 1U

static const char *scan_sample_model_name(enum scan_sample_model model)
{
    return model == SCAN_SAMPLE_PER_BIT ? "per-bit" : "per-byte";
}

static bool scan_sample_record_is_valid(const struct scan_sample_record *record)
{
    const struct scan_sample_result *result = record == NULL ? NULL : record->result;
    return record != NULL && record->library != NULL && record->cut_operation_index > 0U &&
           (record->model == SCAN_SAMPLE_PER_BIT || record->model == SCAN_SAMPLE_PER_BYTE) &&
           result != NULL && result->details != NULL &&
           (result->choice_count == 0U || result->choices != NULL);
}

/* Maps a builder status to the scan status with the same meaning. */
static enum scan_status scan_sample_status_from_jsonl(enum jsonl_status status)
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

static enum jsonl_status scan_sample_put_counts(struct jsonl_record *json,
                                                const struct scan_sample_result *result)
{
    enum jsonl_status status = jsonl_put_uint(json, "sample_count", result->sample_count);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "violating_sample_count", result->violating_sample_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "first_violation_sample", result->first_violation_sample);
    }
    return status;
}

static enum jsonl_status scan_sample_put_outcome(struct jsonl_record *json,
                                                 const struct scan_sample_result *result)
{
    enum jsonl_status status = JSONL_STATUS_OK;
    if (result->violation_rule == NULL) {
        status = jsonl_put_null(json, "violation_rule");
    } else {
        status = jsonl_put_string(json, "violation_rule", result->violation_rule);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "details", result->details);
    }
    return status;
}

static enum jsonl_status scan_sample_put_choices(struct jsonl_record *json,
                                                 const struct scan_sample_result *result)
{
    enum jsonl_status status = jsonl_key(json, "choice_sequence");
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (size_t index = 0U; status == JSONL_STATUS_OK && index < result->choice_count; ++index) {
        status = jsonl_add_uint(json, result->choices[index]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_array(json);
    }
    return status;
}

static enum jsonl_status scan_sample_build_record(struct jsonl_record *json,
                                                  const struct scan_sample_record *record)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", SCAN_SAMPLE_RECORD_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "sample_result");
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
        status = jsonl_put_string(json, "model", scan_sample_model_name(record->model));
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "max_value_changes", record->max_value_changes);
    }
    if (status == JSONL_STATUS_OK) {
        status = scan_sample_put_counts(json, record->result);
    }
    if (status == JSONL_STATUS_OK) {
        status = scan_sample_put_outcome(json, record->result);
    }
    if (status == JSONL_STATUS_OK) {
        status = scan_sample_put_choices(json, record->result);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

enum scan_status scan_sample_record_write(FILE *stream, const struct scan_sample_record *record)
{
    if (stream == NULL || !scan_sample_record_is_valid(record)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = scan_sample_build_record(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return scan_sample_status_from_jsonl(status);
}
