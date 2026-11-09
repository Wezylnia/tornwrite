#ifndef COMPARISON_RECORD_FIELDS_H
#define COMPARISON_RECORD_FIELDS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <comparison/comparison.h>
#include <jsonl/jsonl.h>

/* Maps a JSON Lines status to the comparison status with the same meaning. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_status_from_jsonl(enum jsonl_status status);

/* Reports whether the arguments that every record writer takes are usable. */
bool comparison_writer_arguments_valid(const FILE *stream, const char *library,
                                       const struct comparison_config *config);

/* Returns the record name of a cut kind: `clean` for a power cut, `torn` for a torn program. */
const char *comparison_cut_kind_name(enum comparison_cut_kind kind);

/* Begins the record object and puts the fields that every comparison record starts with: the
 * schema version, the record type, the library and the workload seed. */
COMPARISON_WARN_UNUSED_RESULT enum jsonl_status
comparison_put_header(struct jsonl_record *json, const char *record_type, const char *library,
                      const struct comparison_config *config);

/* Begins the record object and puts the fields that every comparison record starts with, with the
 * schema version `schema_version` in place of the current one: the schema version, the record type,
 * the library and the workload seed. */
COMPARISON_WARN_UNUSED_RESULT enum jsonl_status
comparison_put_versioned_header(struct jsonl_record *json, uint64_t schema_version,
                                const char *record_type, const char *library,
                                const struct comparison_config *config);

/* Puts the five flash counters of `work`: erases, programs, program bytes, reads and read bytes. */
COMPARISON_WARN_UNUSED_RESULT enum jsonl_status
comparison_put_flash_fields(struct jsonl_record *json, const struct comparison_flash_work *work);

/* Puts `key` with the value `value`, or null when `computed` is not OK. */
COMPARISON_WARN_UNUSED_RESULT enum jsonl_status
comparison_put_optional_uint(struct jsonl_record *json, const char *key,
                             enum comparison_status computed, uint64_t value);

/* Ends the record object when `status` is OK, writes the record as one line to `stream`, and maps
 * the outcome to a comparison status. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_emit(FILE *stream, struct jsonl_record *json, enum jsonl_status status);

#endif
