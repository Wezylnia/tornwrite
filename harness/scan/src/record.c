#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <jsonl/jsonl.h>
#include <scan/record.h>

/* The record schema version of docs/record-schema.md. */
#define SCAN_RECORD_SCHEMA_VERSION 1U

static const char *scan_fault_model_name(enum scan_fault_model fault_model)
{
    switch (fault_model) {
    case SCAN_FAULT_INVALID:
        return NULL;
    case SCAN_FAULT_CLEAN_CUT:
        return "clean_cut";
    case SCAN_FAULT_TORN_PROGRAM:
        return "torn_program";
    case SCAN_FAULT_TORN_ERASE:
        return "torn_erase";
    case SCAN_FAULT_WEAK_SECTOR:
        return "weak_sector";
    }
    return NULL;
}

/* Returns the record type of a case. The retry adds a word to the base name, the preload adds one
 * to the base name, the units add theirs as the explore records do, and the resident keys and the
 * collection add their words to the preload. The combinations that the writer refuses have no name.
 */
static const char *scan_record_type_name(bool retry, bool units, bool preload, bool resident_keys,
                                         bool collection)
{
    if (collection) {
        return retry ? "scan_collection_preload_retry_result" : "scan_collection_preload_result";
    }
    if (resident_keys) {
        return retry ? "scan_resident_preload_retry_result" : "scan_resident_preload_result";
    }
    if (units && preload) {
        return retry ? "scan_units_preload_retry_result" : "scan_units_preload_result";
    }
    if (units) {
        return retry ? "scan_units_retry_result" : "scan_units_result";
    }
    if (preload) {
        return retry ? "scan_preload_retry_result" : "scan_preload_result";
    }
    return retry ? "scan_retry_result" : "scan_result";
}

static bool scan_record_is_valid(const struct scan_record *record)
{
    return record != NULL && record->library != NULL && record->details != NULL &&
           record->cut_operation_index > 0U && scan_fault_model_name(record->fault_model) != NULL &&
           (record->choice_count == 0U || record->choice_sequence != NULL) &&
           (!record->resident_keys || record->preload) &&
           (!record->collection || (record->preload && !record->resident_keys)) &&
           !(record->units && (record->resident_keys || record->collection));
}

enum scan_status scan_status_from_jsonl(enum jsonl_status status)
{
    static const struct {
        enum jsonl_status from;
        enum scan_status to;
    } mapping[] = {
        {JSONL_STATUS_OK, SCAN_STATUS_OK},
        {JSONL_STATUS_INVALID_ARGUMENT, SCAN_STATUS_INVALID_ARGUMENT},
        {JSONL_STATUS_NO_MEMORY, SCAN_STATUS_NO_MEMORY},
        {JSONL_STATUS_COUNTER_OVERFLOW, SCAN_STATUS_COUNTER_OVERFLOW},
        {JSONL_STATUS_IO_ERROR, SCAN_STATUS_IO_ERROR},
    };
    for (size_t index = 0U; index < sizeof(mapping) / sizeof(mapping[0]); ++index) {
        if (mapping[index].from == status) {
            return mapping[index].to;
        }
    }
    return SCAN_STATUS_IO_ERROR;
}

static enum jsonl_status scan_put_choices(struct jsonl_record *json,
                                          const uint32_t *choice_sequence, size_t choice_count)
{
    enum jsonl_status status = jsonl_key(json, "choice_sequence");
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (size_t index = 0U; status == JSONL_STATUS_OK && index < choice_count; ++index) {
        status = jsonl_add_uint(json, choice_sequence[index]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_array(json);
    }
    return status;
}

static enum jsonl_status scan_put_violation(struct jsonl_record *json, const char *violation_rule)
{
    if (violation_rule == NULL) {
        return jsonl_put_null(json, "violation_rule");
    }
    return jsonl_put_string(json, "violation_rule", violation_rule);
}

static enum jsonl_status scan_build_record(struct jsonl_record *json,
                                           const struct scan_record *record)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", SCAN_RECORD_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status =
            jsonl_put_string(json, "record_type",
                             scan_record_type_name(record->retry, record->units, record->preload,
                                                   record->resident_keys, record->collection));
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
        status = jsonl_put_string(json, "fault_model", scan_fault_model_name(record->fault_model));
    }
    if (status == JSONL_STATUS_OK) {
        status = scan_put_choices(json, record->choice_sequence, record->choice_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = scan_put_violation(json, record->violation_rule);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "details", record->details);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

/* The schema version of the uncut record, which is newer than that of the case records. */
#define SCAN_UNCUT_RECORD_SCHEMA_VERSION 2U

static enum jsonl_status scan_build_uncut_record(struct jsonl_record *json,
                                                 const struct scan_uncut_record *record)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", SCAN_UNCUT_RECORD_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "scan_uncut_result");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", record->library);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "workload_seed", record->workload_seed);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_null(json, "cut_operation_index");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "fault_model", "none");
    }
    if (status == JSONL_STATUS_OK) {
        status = scan_put_choices(json, record->choice_sequence, record->choice_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = scan_put_violation(json, record->violation_rule);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "details", record->details);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "retry_interrupted_update", record->retry);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "preload_before_update", record->preload);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "choose_completed_units", record->units);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "resident_keys", record->resident_keys);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "preload_collection", record->collection);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

enum scan_status scan_uncut_record_write(FILE *stream, const struct scan_uncut_record *record)
{
    if (stream == NULL || record == NULL || record->library == NULL || record->details == NULL ||
        (record->choice_count > 0U && record->choice_sequence == NULL)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }

    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = scan_build_uncut_record(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return scan_status_from_jsonl(status);
}

/* The schema version of the closing record of a campaign. */
#define SCAN_CAMPAIGN_END_SCHEMA_VERSION 2U

static enum jsonl_status
scan_build_campaign_end_record(struct jsonl_record *json,
                               const struct scan_campaign_end_record *record)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", SCAN_CAMPAIGN_END_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "scan_campaign_end");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", record->library);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "workload_seed", record->workload_seed);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "record_count", record->record_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "violation_count", record->violation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

enum scan_status scan_campaign_end_write(FILE *stream,
                                         const struct scan_campaign_end_record *record)
{
    if (stream == NULL || record == NULL || record->library == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = scan_build_campaign_end_record(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return scan_status_from_jsonl(status);
}

enum scan_status scan_record_write(FILE *stream, const struct scan_record *record)
{
    if (stream == NULL || !scan_record_is_valid(record)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }

    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = scan_build_record(json, record);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return scan_status_from_jsonl(status);
}
