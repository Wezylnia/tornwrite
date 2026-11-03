#include <stdbool.h>
#include <stdio.h>

#include <comparison/comparison.h>
#include <jsonl/jsonl.h>

#include "record_fields.h"

/* Puts the bound counters of one row under the bound_ names. */
static enum jsonl_status comparison_put_bound_fields(struct jsonl_record *json,
                                                     const struct comparison_flash_work *work)
{
    enum jsonl_status status = jsonl_put_uint(json, "bound_erase_count", work->erase_count);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "bound_program_count", work->program_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "bound_program_bytes", work->program_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "bound_read_count", work->read_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "bound_read_bytes", work->read_bytes);
    }
    return status;
}

/* Puts the observed counters of one row under the observed_ names: the values when the adapter ran
 * the operation kind, and null otherwise. */
static enum jsonl_status comparison_put_observed_fields(struct jsonl_record *json, bool observed,
                                                        const struct comparison_flash_work *work)
{
    const enum comparison_status known =
        observed ? COMPARISON_STATUS_OK : COMPARISON_STATUS_INVALID_ARGUMENT;
    enum jsonl_status status =
        comparison_put_optional_uint(json, "observed_erase_count", known, work->erase_count);
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_optional_uint(json, "observed_program_count", known,
                                              work->program_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_optional_uint(json, "observed_program_bytes", known,
                                              work->program_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_optional_uint(json, "observed_read_count", known, work->read_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_optional_uint(json, "observed_read_bytes", known, work->read_bytes);
    }
    return status;
}

/* The schema version of the flashkv bound record: version 2 adds the simulated time of the bound.
 */
#define COMPARISON_FLASHKV_BOUND_SCHEMA_VERSION 2U

/* Puts the fields of one row of the flashkv bound. */
static enum jsonl_status comparison_put_flashkv_bound(struct jsonl_record *json,
                                                      const char *library,
                                                      const struct comparison_config *config,
                                                      const char *operation,
                                                      const struct comparison_bound_row *row)
{
    enum jsonl_status status = comparison_put_versioned_header(
        json, COMPARISON_FLASHKV_BOUND_SCHEMA_VERSION, "comparison_flashkv_bound", library, config);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "operation", operation);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "observed_run", row->observed_run);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_bound_fields(json, &row->bound);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "bound_simulated_time_ns", row->bound_simulated_time_ns);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_observed_fields(json, row->observed_run, &row->observed_worst);
    }
    return status;
}

enum comparison_status comparison_write_flashkv_bound_record(FILE *stream, const char *library,
                                                             const struct comparison_config *config,
                                                             const char *operation,
                                                             const struct comparison_bound_row *row)
{
    struct jsonl_record *json = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (!comparison_writer_arguments_valid(stream, library, config) || operation == NULL ||
        row == NULL) {
        return status;
    }
    status = comparison_status_from_jsonl(jsonl_record_create(&json));
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_emit(
            stream, json, comparison_put_flashkv_bound(json, library, config, operation, row));
    }
    jsonl_record_destroy(json);
    return status;
}
