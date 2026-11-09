#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <comparison/comparison.h>
#include <jsonl/jsonl.h>

#include "record_fields.h"

/* The schema version of the progress record: version 2 of docs/record-schema.md. */
#define COMPARISON_PROGRESS_SCHEMA_VERSION 2U

/* Puts the fields of `work`: flash operations, five flash counters and the simulated time. */
static enum jsonl_status comparison_put_work_fields(struct jsonl_record *json,
                                                    const struct comparison_work *work)
{
    enum jsonl_status status = jsonl_put_uint(json, "operation_count", work->operation_count);

    if (status == JSONL_STATUS_OK) {
        status = comparison_put_flash_fields(json, &work->flash);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "simulated_time_ns", work->simulated_time_ns);
    }
    return status;
}

/* Puts `key` as an object of the fields of `work`. */
static enum jsonl_status comparison_put_work_object(struct jsonl_record *json, const char *key,
                                                    const struct comparison_work *work)
{
    enum jsonl_status status = jsonl_key(json, key);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_work_fields(json, work);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

/* Puts `key` as an array with one work object for each of the first `count` entries of `works`, in
 * order. */
static enum jsonl_status comparison_put_work_array(struct jsonl_record *json, const char *key,
                                                   const struct comparison_work *works,
                                                   uint32_t count)
{
    enum jsonl_status status = jsonl_key(json, key);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (uint32_t index = 0U; status == JSONL_STATUS_OK && index < count; ++index) {
        status = jsonl_begin_object(json);
        if (status == JSONL_STATUS_OK) {
            status = comparison_put_work_fields(json, &works[index]);
        }
        if (status == JSONL_STATUS_OK) {
            status = jsonl_end_object(json);
        }
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_array(json);
    }
    return status;
}

/* Puts the cut, the counts and the budget of a progress measure. */
static enum jsonl_status
comparison_put_progress_counts(struct jsonl_record *json,
                               const struct comparison_recovery_progress *progress)
{
    enum jsonl_status status = jsonl_put_uint(json, "cut_position", progress->cut_position);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "step_index", progress->step_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "cut_operation_index", progress->cut_operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "interruption_count", progress->interruption_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "cut_kind", comparison_cut_kind_name(progress->cut_kind));
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "budget_divisor", progress->budget_divisor);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "budget_operation_count", progress->budget_operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "interrupted_count", progress->interrupted_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "finished_within_budget", progress->finished_within_budget);
    }
    return status;
}

/* Puts the fields of a progress measure, in the order of docs/record-schema.md. */
static enum jsonl_status
comparison_put_progress(struct jsonl_record *json, const char *library,
                        const struct comparison_config *config,
                        const struct comparison_recovery_progress *progress)
{
    enum jsonl_status status = comparison_put_versioned_header(
        json, COMPARISON_PROGRESS_SCHEMA_VERSION, "comparison_recovery_progress", library, config);

    if (status == JSONL_STATUS_OK) {
        status = comparison_put_progress_counts(json, progress);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_int(json, "mount_status", progress->mount_status);
    }
    if (status == JSONL_STATUS_OK) {
        status = progress->probed ? jsonl_put_int(json, "probe_status", progress->probe_status)
                                  : jsonl_put_null(json, "probe_status");
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_work_object(json, "reference_work", &progress->reference_work);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_work_object(json, "interrupted_work", &progress->interrupted_work);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_work_array(json, "interrupted_works", progress->interrupted_works,
                                           progress->interrupted_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_work_object(json, "final_work", &progress->final_work);
    }
    return status;
}

enum comparison_status
comparison_write_recovery_progress_record(FILE *stream, const char *library,
                                          const struct comparison_config *config,
                                          const struct comparison_recovery_progress *progress)
{
    struct jsonl_record *json = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (!comparison_writer_arguments_valid(stream, library, config) || progress == NULL ||
        progress->interrupted_count > COMPARISON_PROGRESS_MAX_INTERRUPTIONS) {
        return status;
    }
    status = comparison_status_from_jsonl(jsonl_record_create(&json));
    if (status == COMPARISON_STATUS_OK) {
        status =
            comparison_emit(stream, json, comparison_put_progress(json, library, config, progress));
    }
    jsonl_record_destroy(json);
    return status;
}
