/* Writes the oracle check of a progress measure as a comparison_progress_oracle record. */

#include <stdio.h>

#include <comparison/comparison.h>
#include <jsonl/jsonl.h>
#include <oracle/oracle.h>

#include "record_fields.h"

/* Puts the fields of the oracle check, in the order of docs/record-schema.md. The rule of a check
 * that found no violation, and of a measure that did not check, is "none"; a check whose store read
 * failed names "store_error_during_check". */
static enum jsonl_status
comparison_put_oracle_outcome(struct jsonl_record *json,
                              const struct comparison_progress_oracle *oracle)
{
    const char *rule_name = oracle->store_error
                                ? oracle_failure_rule_name(ORACLE_STATUS_STORE_ERROR)
                                : oracle_rule_name(oracle->rule);
    enum jsonl_status status = jsonl_put_bool(json, "checked", oracle->checked);

    if (status == JSONL_STATUS_OK) {
        status = rule_name == NULL ? jsonl_put_string(json, "rule", "none")
                                   : jsonl_put_string(json, "rule", rule_name);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_int(json, "store_status", oracle->store_status);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "keys_checked", oracle->keys_checked);
    }
    return status;
}

/* Puts the fields of the record: the header, the cut and the outcome of the check. */
static enum jsonl_status
comparison_put_oracle_record(struct jsonl_record *json, const char *library,
                             const struct comparison_config *config,
                             const struct comparison_recovery_progress *progress)
{
    enum jsonl_status status =
        comparison_put_header(json, "comparison_progress_oracle", library, config);

    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "cut_position", progress->cut_position);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "interruption_count", progress->interruption_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "cut_kind", comparison_cut_kind_name(progress->cut_kind));
    }
    if (status == JSONL_STATUS_OK) {
        status = comparison_put_oracle_outcome(json, &progress->oracle);
    }
    return status;
}

enum comparison_status
comparison_write_progress_oracle_record(FILE *stream, const char *library,
                                        const struct comparison_config *config,
                                        const struct comparison_recovery_progress *progress)
{
    struct jsonl_record *json = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (!comparison_writer_arguments_valid(stream, library, config) || progress == NULL) {
        return status;
    }
    status = comparison_status_from_jsonl(jsonl_record_create(&json));
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_emit(stream, json,
                                 comparison_put_oracle_record(json, library, config, progress));
    }
    jsonl_record_destroy(json);
    return status;
}
