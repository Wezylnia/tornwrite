#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <double_read/record.h>
#include <jsonl/jsonl.h>

/* The record schema version of docs/record-schema.md. */
#define DOUBLE_READ_RECORD_SCHEMA_VERSION 1U

static const char *const double_read_event_names[DOUBLE_READ_EVENT_KIND_COUNT] = {
    "read_again_by_one_instance",
    "read_again_by_a_later_instance",
    "programmed_while_unsettled",
    "programmed_without_a_read",
};

const char *double_read_event_name(enum double_read_event_kind kind)
{
    const unsigned int index = (unsigned int)kind;
    return index < DOUBLE_READ_EVENT_KIND_COUNT ? double_read_event_names[index] : NULL;
}

/* Maps a builder status to the status with the same meaning. */
static enum double_read_status status_from_jsonl(enum jsonl_status status)
{
    switch (status) {
    case JSONL_STATUS_OK:
        return DOUBLE_READ_STATUS_OK;
    case JSONL_STATUS_INVALID_ARGUMENT:
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    case JSONL_STATUS_NO_MEMORY:
        return DOUBLE_READ_STATUS_NO_MEMORY;
    case JSONL_STATUS_COUNTER_OVERFLOW:
        return DOUBLE_READ_STATUS_COUNTER_OVERFLOW;
    case JSONL_STATUS_IO_ERROR:
        break;
    }
    return DOUBLE_READ_STATUS_IO_ERROR;
}

static bool run_is_valid(const struct double_read_run *run)
{
    return run != NULL && run->library != NULL && run->cut_operation_index > 0U &&
           (run->choice_count == 0U || run->choices != NULL);
}

static bool stack_is_valid(const struct double_read_call_stack *stack)
{
    return stack != NULL && (stack->count == 0U || stack->offsets != NULL);
}

static bool site_is_valid(const struct double_read_site *site)
{
    return site != NULL && double_read_event_name(site->kind) != NULL &&
           stack_is_valid(&site->stack) && site->run_count > 0U && site->first_run > 0U &&
           site->event_count >= site->run_count && site->first_event.kind == site->kind;
}

/* Writes the fields that name the run or the case, from `schema_version` to
 * `choose_completed_units`. */
static enum jsonl_status put_run(struct jsonl_record *json, const char *record_type,
                                 const struct double_read_run *run)
{
    enum jsonl_status status =
        jsonl_put_uint(json, "schema_version", DOUBLE_READ_RECORD_SCHEMA_VERSION);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", record_type);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "library", run->library);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "workload_seed", run->workload_seed);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "cut_operation_index", run->cut_operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "max_value_changes", run->max_value_changes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "retry_interrupted_update", run->retry_interrupted_update);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "preload_before_update", run->preload_before_update);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "choose_completed_units", run->choose_completed_units);
    }
    return status;
}

static enum jsonl_status put_choices(struct jsonl_record *json, const char *key,
                                     const struct double_read_run *run)
{
    enum jsonl_status status = jsonl_key(json, key);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (size_t index = 0U; status == JSONL_STATUS_OK && index < run->choice_count; ++index) {
        status = jsonl_add_uint(json, run->choices[index]);
    }
    return status == JSONL_STATUS_OK ? jsonl_end_array(json) : status;
}

static enum jsonl_status put_stack(struct jsonl_record *json,
                                   const struct double_read_call_stack *stack)
{
    enum jsonl_status status = jsonl_key(json, "call_stack");
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (size_t index = 0U; status == JSONL_STATUS_OK && index < stack->count; ++index) {
        status = jsonl_add_uint(json, stack->offsets[index]);
    }
    return status == JSONL_STATUS_OK ? jsonl_end_array(json) : status;
}

static enum jsonl_status put_event(struct jsonl_record *json, const struct double_read_event *event)
{
    enum jsonl_status status = jsonl_put_string(json, "event", double_read_event_name(event->kind));
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_index", event->operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "instance", event->instance);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "byte_address", event->byte_address);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "previous_operation_index", event->previous_operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "previous_instance", event->previous_instance);
    }
    return status;
}

static enum jsonl_status put_site(struct jsonl_record *json, const struct double_read_run *run,
                                  const struct double_read_site *site)
{
    enum jsonl_status status = jsonl_put_string(json, "event", double_read_event_name(site->kind));
    if (status == JSONL_STATUS_OK) {
        status = put_stack(json, &site->stack);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "event_count", site->event_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "run_count", site->run_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "first_run", site->first_run);
    }
    if (status == JSONL_STATUS_OK) {
        status = put_choices(json, "first_choice_sequence", run);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "first_operation_index", site->first_event.operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "first_instance", site->first_event.instance);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "first_byte_address", site->first_event.byte_address);
    }
    return status;
}

/* Builds one record, with the event fields when `event` is given and the site fields when `site`
 * is given, and writes it as one line. */
static enum double_read_status write_record(FILE *stream, const char *record_type,
                                            const struct double_read_run *run,
                                            const struct double_read_event *event,
                                            const struct double_read_call_stack *stack,
                                            const struct double_read_site *site)
{
    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = put_run(json, record_type, run);
    }
    if (status == JSONL_STATUS_OK && event != NULL) {
        status = put_choices(json, "choice_sequence", run);
        status = status == JSONL_STATUS_OK ? put_event(json, event) : status;
        status = status == JSONL_STATUS_OK ? put_stack(json, stack) : status;
    }
    if (status == JSONL_STATUS_OK && site != NULL) {
        status = put_site(json, run, site);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return status_from_jsonl(status);
}

enum double_read_status double_read_write_event(FILE *stream, const struct double_read_run *run,
                                                const struct double_read_event *event,
                                                const struct double_read_call_stack *stack)
{
    if (stream == NULL || !run_is_valid(run) || event == NULL ||
        double_read_event_name(event->kind) == NULL || !stack_is_valid(stack)) {
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    return write_record(stream, "double_read_event", run, event, stack, NULL);
}

/* Tells whether the site numbers of the result are each at least 1 and strictly ascending, with a
 * list for a non-zero count. */
static bool run_result_numbers_are_valid(const struct double_read_run_result *result)
{
    if (result->site_count > 0U && result->site_numbers == NULL) {
        return false;
    }
    for (size_t index = 0U; index < result->site_count; ++index) {
        const uint64_t number = result->site_numbers[index];
        if (number == 0U || (index > 0U && number <= result->site_numbers[index - 1U])) {
            return false;
        }
    }
    return true;
}

/* Tells whether the outcome is a run that the record can name: a number of at least 1, site numbers
 * that are valid, and no violation rule for a pruned run. */
static bool run_result_is_valid(const struct double_read_run_result *result)
{
    return result != NULL && result->run_number > 0U && run_result_numbers_are_valid(result) &&
           (!result->pruned || result->violation_rule == NULL);
}

/* Writes the fields of the outcome of a run, from `run_number` to `site_numbers`. */
static enum jsonl_status put_run_result(struct jsonl_record *json,
                                        const struct double_read_run_result *result)
{
    enum jsonl_status status = jsonl_put_uint(json, "run_number", result->run_number);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_bool(json, "pruned", result->pruned);
    }
    if (status == JSONL_STATUS_OK && result->violation_rule == NULL) {
        status = jsonl_put_null(json, "violation_rule");
    } else if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "violation_rule", result->violation_rule);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_key(json, "site_numbers");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (size_t index = 0U; status == JSONL_STATUS_OK && index < result->site_count; ++index) {
        status = jsonl_add_uint(json, result->site_numbers[index]);
    }
    return status == JSONL_STATUS_OK ? jsonl_end_array(json) : status;
}

enum double_read_status double_read_write_run_result(FILE *stream,
                                                     const struct double_read_run *run,
                                                     const struct double_read_run_result *result)
{
    if (stream == NULL || !run_is_valid(run) || !run_result_is_valid(result)) {
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = put_run(json, "double_read_run_result", run);
    }
    if (status == JSONL_STATUS_OK) {
        status = put_run_result(json, result);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return status_from_jsonl(status);
}

enum double_read_status double_read_write_site(FILE *stream, const struct double_read_run *run,
                                               const struct double_read_site *site)
{
    if (stream == NULL || !run_is_valid(run) || !site_is_valid(site)) {
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    return write_record(stream, "double_read_site", run, NULL, NULL, site);
}
