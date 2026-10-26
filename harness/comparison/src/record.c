#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <comparison/comparison.h>
#include <jsonl/jsonl.h>
#include <workload/workload.h>

/* The record schema version of docs/record-schema.md. */
#define COMPARISON_RECORD_SCHEMA_VERSION 1U

static enum comparison_status comparison_status_from_jsonl(enum jsonl_status status)
{
    switch (status) {
    case JSONL_STATUS_OK:
        return COMPARISON_STATUS_OK;
    case JSONL_STATUS_INVALID_ARGUMENT:
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    case JSONL_STATUS_NO_MEMORY:
        return COMPARISON_STATUS_NO_MEMORY;
    case JSONL_STATUS_COUNTER_OVERFLOW:
        return COMPARISON_STATUS_COUNTER_OVERFLOW;
    case JSONL_STATUS_IO_ERROR:
    default:
        return COMPARISON_STATUS_IO_ERROR;
    }
}

/* Reports whether the arguments that every record writer takes are usable. */
static bool comparison_writer_arguments_valid(const FILE *stream, const char *library,
                                              const struct comparison_config *config)
{
    return stream != NULL && library != NULL && config != NULL;
}

/* The record name of a step kind. */
static const char *comparison_step_name(enum comparison_step_kind kind)
{
    switch (kind) {
    case COMPARISON_STEP_GET:
        return "get";
    case COMPARISON_STEP_PUT:
        return "put";
    case COMPARISON_STEP_DELETE:
        return "delete";
    case COMPARISON_STEP_RESTART:
    default:
        return "restart";
    }
}

/* Puts the fields that every comparison record starts with: the schema version, the record type,
 * the library and the workload seed. */
static enum jsonl_status comparison_put_header(struct jsonl_record *json, const char *record_type,
                                               const char *library,
                                               const struct comparison_config *config)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", COMPARISON_RECORD_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", record_type);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", library);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "workload_seed", config->workload_seed);
    }
    return status;
}

/* Puts the five flash counters of `work`. */
static enum jsonl_status comparison_put_flash_fields(struct jsonl_record *json,
                                                     const struct comparison_flash_work *work)
{
    enum jsonl_status status = jsonl_put_uint(json, "erase_count", work->erase_count);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "program_count", work->program_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "program_bytes", work->program_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "read_count", work->read_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "read_bytes", work->read_bytes);
    }
    return status;
}

/* Puts `key` as an object of the five flash counters of `work`. */
static enum jsonl_status comparison_put_flash_object(struct jsonl_record *json, const char *key,
                                                     const struct comparison_flash_work *work)
{
    enum jsonl_status status = jsonl_key(json, key);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_flash_fields(json, work);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

/* Puts `key` as an object of the count, the mean, the 99th percentile and the worst time of
 * `latency`. */
static enum jsonl_status comparison_put_latency_object(struct jsonl_record *json, const char *key,
                                                       const struct comparison_latency *latency)
{
    enum jsonl_status status = jsonl_key(json, key);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "count", latency->count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "mean_ns", latency->mean_ns);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "p99_ns", latency->p99_ns);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "worst_ns", latency->worst_ns);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

/* Puts `key` with the value `value`, or null when `computed` is not OK. */
static enum jsonl_status comparison_put_optional_uint(struct jsonl_record *json, const char *key,
                                                      enum comparison_status computed,
                                                      uint64_t value)
{
    return computed == COMPARISON_STATUS_OK ? jsonl_put_uint(json, key, value)
                                            : jsonl_put_null(json, key);
}

/* Closes the top-level object of `json` and writes the finished record to `stream`. Maps the
 * builder status. */
static enum comparison_status comparison_emit(FILE *stream, struct jsonl_record *json,
                                              enum jsonl_status status)
{
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    return comparison_status_from_jsonl(status);
}

/* Puts the fields of one step. */
static enum jsonl_status comparison_put_step(struct jsonl_record *json, const char *library,
                                             const struct comparison_config *config,
                                             size_t step_index, const struct comparison_step *step)
{
    enum jsonl_status status = comparison_put_header(json, "comparison_step", library, config);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "step_index", step_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "kind", comparison_step_name(step->kind));
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_index", step->operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_int(json, "status", step->status);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "first_operation", step->first_operation);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_count", step->work.operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_flash_fields(json, &step->work.flash);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "simulated_time_ns", step->work.simulated_time_ns);
    }
    return status;
}

/* Puts the fields of one cut and its recovery. The probe status is null when no probe ran. */
static enum jsonl_status comparison_put_recovery(struct jsonl_record *json, const char *library,
                                                 const struct comparison_config *config,
                                                 const struct comparison_recovery *recovery)
{
    const struct comparison_work *work = &recovery->recovery_work;
    enum jsonl_status status = comparison_put_header(json, "comparison_recovery", library, config);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "cut_position", recovery->cut_position);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "step_index", recovery->step_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "cut_operation_index", recovery->cut_operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "interrupted_operation_count",
                                recovery->interrupted_operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_int(json, "interrupted_status", recovery->interrupted_status);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_int(json, "mount_status", recovery->mount_status);
    }
    if (status == JSONL_STATUS_OK) {
        status = recovery->probed ? jsonl_put_int(json, "probe_status", recovery->probe_status)
                                  : jsonl_put_null(json, "probe_status");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "recovery_operation_count", work->operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "recovery_erase_count", work->flash.erase_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "recovery_program_count", work->flash.program_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "recovery_program_bytes", work->flash.program_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "recovery_read_count", work->flash.read_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "recovery_read_bytes", work->flash.read_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "recovery_simulated_time_ns", work->simulated_time_ns);
    }
    return status;
}

/* Puts the fields of the wear of a run. The lifetime is null when no sector was erased. */
static enum jsonl_status comparison_put_wear(struct jsonl_record *json, const char *library,
                                             const struct comparison_config *config,
                                             const struct comparison_wear *wear)
{
    uint64_t lifetime = 0U;
    bool bounded = false;
    const enum comparison_status computed =
        comparison_lifetime_operations(wear->endurance_erases, config->operation_count,
                                       wear->max_sector_erase_count, &lifetime, &bounded);
    enum jsonl_status status = comparison_put_header(json, "comparison_wear", library, config);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "sector_count", wear->sector_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "endurance_erases", wear->endurance_erases);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "total_erase_count", wear->total_erase_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "min_sector_erase_count", wear->min_sector_erase_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "max_sector_erase_count", wear->max_sector_erase_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_optional_uint(json, "lifetime_operations",
                                              computed == COMPARISON_STATUS_OK && bounded
                                                  ? COMPARISON_STATUS_OK
                                                  : COMPARISON_STATUS_INVALID_ARGUMENT,
                                              lifetime);
    }
    return status;
}

/* Puts the totals, the summaries and the latency of one kind per object of a run. */
static enum jsonl_status comparison_put_run_totals(struct jsonl_record *json,
                                                   const struct comparison_run *run)
{
    enum jsonl_status status = jsonl_put_uint(json, "restart_count", run->restart_count);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "refused_put_count", run->refused_put_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "payload_bytes", run->payload_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "program_bytes", run->total.flash.program_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "erase_count", run->total.flash.erase_count);
    }
    return status;
}

/* Puts the ratios of a run: the write amplification and the erases per mebibyte of payload. */
static enum jsonl_status comparison_put_run_ratios(struct jsonl_record *json,
                                                   const struct comparison_run *run)
{
    uint64_t milli = 0U;
    enum comparison_status computed = comparison_write_amplification_milli(
        run->total.flash.program_bytes, run->payload_bytes, &milli);
    enum jsonl_status status =
        comparison_put_optional_uint(json, "write_amplification_milli", computed, milli);

    if (status == JSONL_STATUS_OK) {
        computed = comparison_erases_per_mib_milli(run->total.flash.erase_count, run->payload_bytes,
                                                   &milli);
        status =
            comparison_put_optional_uint(json, "erases_per_mib_payload_milli", computed, milli);
    }
    return status;
}

/* Puts the fields of one measured run. */
static enum jsonl_status comparison_put_run(struct jsonl_record *json, const char *library,
                                            const struct comparison_config *config,
                                            const struct comparison_run *run)
{
    enum jsonl_status status = comparison_put_header(json, "comparison_run", library, config);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "key_count", config->key_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_count", config->operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "restart_interval", config->restart_interval);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "sector_size_bytes", config->geometry.sector_size_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "sector_count", config->geometry.sector_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "program_unit_bytes", config->geometry.program_unit_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "flash_operation_count", run->total.operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "simulated_time_ns", run->total.simulated_time_ns);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_run_totals(json, run);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_run_ratios(json, run);
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_flash_object(json, "largest_put_work", &run->largest_put_work);
    }
    if (status == JSONL_STATUS_OK) {
        status =
            comparison_put_flash_object(json, "largest_restart_work", &run->largest_restart_work);
    }
    return status;
}

/* Puts the latency object of every step kind of a run, in the order of the kinds. */
static enum jsonl_status comparison_put_run_latency(struct jsonl_record *json,
                                                    const struct comparison_run *run)
{
    enum jsonl_status status = jsonl_key(json, "latency");

    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    for (size_t kind = 0U; status == JSONL_STATUS_OK && kind < COMPARISON_STEP_KIND_COUNT; ++kind) {
        status = comparison_put_latency_object(
            json, comparison_step_name((enum comparison_step_kind)kind), &run->latency[kind]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

enum comparison_status comparison_write_step_record(FILE *stream, const char *library,
                                                    const struct comparison_config *config,
                                                    size_t step_index,
                                                    const struct comparison_step *step)
{
    struct jsonl_record *json = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (!comparison_writer_arguments_valid(stream, library, config) || step == NULL) {
        return status;
    }
    status = comparison_status_from_jsonl(jsonl_record_create(&json));
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_emit(stream, json,
                                 comparison_put_step(json, library, config, step_index, step));
    }
    jsonl_record_destroy(json);
    return status;
}

enum comparison_status comparison_write_recovery_record(FILE *stream, const char *library,
                                                        const struct comparison_config *config,
                                                        const struct comparison_recovery *recovery)
{
    struct jsonl_record *json = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (!comparison_writer_arguments_valid(stream, library, config) || recovery == NULL) {
        return status;
    }
    status = comparison_status_from_jsonl(jsonl_record_create(&json));
    if (status == COMPARISON_STATUS_OK) {
        status =
            comparison_emit(stream, json, comparison_put_recovery(json, library, config, recovery));
    }
    jsonl_record_destroy(json);
    return status;
}

enum comparison_status comparison_write_wear_record(FILE *stream, const char *library,
                                                    const struct comparison_config *config,
                                                    const struct comparison_wear *wear)
{
    struct jsonl_record *json = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (!comparison_writer_arguments_valid(stream, library, config) || wear == NULL) {
        return status;
    }
    status = comparison_status_from_jsonl(jsonl_record_create(&json));
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_emit(stream, json, comparison_put_wear(json, library, config, wear));
    }
    jsonl_record_destroy(json);
    return status;
}

enum comparison_status comparison_write_run_record(FILE *stream, const char *library,
                                                   const struct comparison_config *config,
                                                   const struct comparison_run *run)
{
    struct jsonl_record *json = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (!comparison_writer_arguments_valid(stream, library, config) || run == NULL) {
        return status;
    }
    status = comparison_status_from_jsonl(jsonl_record_create(&json));
    if (status == COMPARISON_STATUS_OK) {
        enum jsonl_status put = comparison_put_run(json, library, config, run);

        if (put == JSONL_STATUS_OK) {
            put = comparison_put_run_latency(json, run);
        }
        status = comparison_emit(stream, json, put);
    }
    jsonl_record_destroy(json);
    return status;
}

/* Puts the fields of one capacity measure. The record holds no seed: the capacity does not depend
 * on one. */
static enum jsonl_status comparison_put_capacity(struct jsonl_record *json, const char *library,
                                                 const struct comparison_capacity *capacity)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", COMPARISON_RECORD_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "comparison_capacity");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", library);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "key_cap", capacity->key_cap);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "keys_stored", capacity->keys_stored);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_int(json, "status_at_stop", capacity->status_at_stop);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "key_limit", capacity->key_limit);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "key_bytes", WL_KEY_BYTES);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "value_bytes", WL_VALUE_BYTES);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "usable_bytes", capacity->usable_bytes);
    }
    return status;
}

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

/* Puts the fields of one row of the flashkv bound. */
static enum jsonl_status comparison_put_flashkv_bound(struct jsonl_record *json,
                                                      const char *library,
                                                      const struct comparison_config *config,
                                                      const char *operation,
                                                      const struct comparison_bound_row *row)
{
    enum jsonl_status status =
        comparison_put_header(json, "comparison_flashkv_bound", library, config);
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
        status = comparison_put_observed_fields(json, row->observed_run, &row->observed_worst);
    }
    return status;
}

enum comparison_status comparison_write_capacity_record(FILE *stream, const char *library,
                                                        const struct comparison_capacity *capacity)
{
    struct jsonl_record *json = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (stream == NULL || library == NULL || capacity == NULL) {
        return status;
    }
    status = comparison_status_from_jsonl(jsonl_record_create(&json));
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_emit(stream, json, comparison_put_capacity(json, library, capacity));
    }
    jsonl_record_destroy(json);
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
