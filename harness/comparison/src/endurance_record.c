#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <comparison/endurance.h>
#include <jsonl/jsonl.h>

#include "record_fields.h"

/* The names of the record's events, in the order of enum comparison_endurance_event_kind. */
static const char *const endurance_event_names[COMPARISON_ENDURANCE_EVENT_COUNT] = {
    "first_failed_flash_operation", "first_user_visible_error", "first_lost_acknowledgement",
    "stop"};

/* The name of a stop reason, or NULL for a value that is not one. */
static const char *endurance_stop_name(enum comparison_endurance_stop reason)
{
    switch (reason) {
    case COMPARISON_ENDURANCE_STOP_OPERATION_CAP:
        return "operation_cap";
    case COMPARISON_ENDURANCE_STOP_MOUNT_FAILED:
        return "mount_failed";
    case COMPARISON_ENDURANCE_STOP_UNUSABLE:
        return "unusable";
    default:
        return NULL;
    }
}

/* Puts the erase counts of one event as the array `sector_erase_counts`. */
static enum jsonl_status endurance_put_counts(struct jsonl_record *json, const uint64_t *counts,
                                              uint64_t sector_count)
{
    enum jsonl_status status = jsonl_key(json, "sector_erase_counts");

    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (uint64_t sector = 0U; status == JSONL_STATUS_OK && sector < sector_count; ++sector) {
        status = jsonl_add_uint(json, counts[sector]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_array(json);
    }
    return status;
}

/* Puts the event `kind` as an object of its operation, its payload and its erase counts, or as
 * null when it did not happen. */
static enum jsonl_status endurance_put_event(struct jsonl_record *json,
                                             const struct comparison_endurance *endurance,
                                             enum comparison_endurance_event_kind kind)
{
    const struct comparison_endurance_event *event = &endurance->events[kind];
    enum jsonl_status status = event->reached ? jsonl_key(json, endurance_event_names[kind])
                                              : jsonl_put_null(json, endurance_event_names[kind]);

    if (!event->reached) {
        return status;
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_index", event->operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "payload_bytes", event->payload_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = endurance_put_counts(
            json, &endurance->event_erase_counts[(size_t)kind * endurance->sector_count],
            endurance->sector_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

/* Puts the mix of the workload as the object `weights`. */
static enum jsonl_status endurance_put_weights(struct jsonl_record *json, const struct wl_mix *mix)
{
    enum jsonl_status status = jsonl_key(json, "weights");

    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "get", mix->weights[WL_OPERATION_GET]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "put", mix->weights[WL_OPERATION_PUT]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "delete", mix->weights[WL_OPERATION_DELETE]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

/* Puts the fields of one measure, in the order of docs/record-schema.md. */
static enum jsonl_status endurance_put_record(struct jsonl_record *json, const char *library,
                                              const struct comparison_config *config,
                                              const struct wl_mix *mix,
                                              const struct comparison_endurance *endurance)
{
    enum jsonl_status status = comparison_put_header(json, "comparison_endurance", library, config);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "key_count", config->key_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = endurance_put_weights(json, mix);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "sector_count", endurance->sector_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "endurance_erases", endurance->endurance_erases);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_cap", endurance->operation_cap);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operations_run", endurance->operations_run);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "stop_reason", endurance_stop_name(endurance->stop_reason));
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "failed_flash_operation_count",
                                endurance->failed_flash_operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "refused_put_count", endurance->refused_put_count);
    }
    for (int kind = 0; status == JSONL_STATUS_OK && kind < COMPARISON_ENDURANCE_EVENT_COUNT;
         ++kind) {
        status = endurance_put_event(json, endurance, (enum comparison_endurance_event_kind)kind);
    }
    return status;
}

/* Reports whether a measure can be written: it has its erase counts, the sector count of the
 * configuration and the stop event. A stop reason that is none of the three has no name, and the
 * record builder rejects the missing string. */
static bool endurance_record_valid(const struct comparison_config *config,
                                   const struct comparison_endurance *endurance)
{
    return endurance->event_erase_counts != NULL &&
           endurance->sector_count == config->geometry.sector_count &&
           endurance->events[COMPARISON_ENDURANCE_EVENT_STOP].reached;
}

enum comparison_status
comparison_write_endurance_record(FILE *stream, const char *library,
                                  const struct comparison_config *config, const struct wl_mix *mix,
                                  const struct comparison_endurance *endurance)
{
    struct jsonl_record *json = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (!comparison_writer_arguments_valid(stream, library, config) || mix == NULL ||
        endurance == NULL || !endurance_record_valid(config, endurance)) {
        return status;
    }
    status = comparison_status_from_jsonl(jsonl_record_create(&json));
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_emit(stream, json,
                                 endurance_put_record(json, library, config, mix, endurance));
    }
    jsonl_record_destroy(json);
    return status;
}
