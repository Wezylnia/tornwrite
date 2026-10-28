#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <jsonl/jsonl.h>
#include <scan/degradation_campaign.h>

#include "scan_internal.h"

/* The record schema version of docs/record-schema.md. */
#define SCAN_DEGRADATION_RECORD_SCHEMA_VERSION 1U

static bool scan_degradation_record_is_valid(const struct scan_degradation_record *record)
{
    return record != NULL && record->library != NULL && record->cut_operation_index > 0U &&
           record->read_value < SCAN_DEGRADATION_READ_VALUE_COUNT && record->result != NULL &&
           record->result->details != NULL;
}

static enum jsonl_status scan_degradation_put_identity(struct jsonl_record *json,
                                                       const struct scan_degradation_record *record)
{
    enum jsonl_status status =
        jsonl_put_uint(json, "schema_version", SCAN_DEGRADATION_RECORD_SCHEMA_VERSION);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "degradation_result");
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
    return status;
}

static enum jsonl_status scan_degradation_put_run(struct jsonl_record *json,
                                                  const struct scan_degradation_record *record)
{
    enum jsonl_status status = jsonl_put_uint(json, "read_value", record->read_value);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "retry_interrupted_update", record->retry_interrupted_update);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "preload_before_update", record->preload_before_update);
    }
    return status;
}

static enum jsonl_status scan_degradation_put_outcome(struct jsonl_record *json,
                                                      const struct scan_deferred_result *result)
{
    enum jsonl_status status =
        jsonl_put_uint(json, "completed_unit_count", result->completed_unit_count);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "settled_byte_count", result->settled_byte_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operations_after_checkpoint",
                                result->operations_after_checkpoint);
    }
    if (status == JSONL_STATUS_OK) {
        status = result->violation_rule == NULL
                     ? jsonl_put_null(json, "violation_rule")
                     : jsonl_put_string(json, "violation_rule", result->violation_rule);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "details", result->details);
    }
    return status;
}

static enum jsonl_status scan_degradation_build_record(struct jsonl_record *json,
                                                       const struct scan_degradation_record *record)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = scan_degradation_put_identity(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = scan_degradation_put_run(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = scan_degradation_put_outcome(json, record->result);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

enum scan_status scan_degradation_record_write(FILE *stream,
                                               const struct scan_degradation_record *record)
{
    if (stream == NULL || !scan_degradation_record_is_valid(record)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = scan_degradation_build_record(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return scan_status_from_jsonl(status);
}
