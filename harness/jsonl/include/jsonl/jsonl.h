#ifndef JSONL_JSONL_H
#define JSONL_JSONL_H

#include <stdint.h>
#include <stdio.h>

#if defined(__GNUC__) || defined(__clang__)
#define JSONL_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define JSONL_WARN_UNUSED_RESULT
#endif

/* Maximum number of nested objects and arrays in one record. */
#define JSONL_MAX_DEPTH 32U

enum jsonl_status {
    JSONL_STATUS_OK = 0,
    JSONL_STATUS_INVALID_ARGUMENT = -1,
    JSONL_STATUS_NO_MEMORY = -2,
    JSONL_STATUS_COUNTER_OVERFLOW = -3,
    JSONL_STATUS_IO_ERROR = -4
};

struct jsonl_record;

/* Creates an empty builder for one JSON value. Clears `record_out` on failure. Returns
 * INVALID_ARGUMENT or NO_MEMORY. A call that returns NO_MEMORY or COUNTER_OVERFLOW can leave part
 * of its text in the record, so such a record is destroyed rather than reused. Argument and
 * placement errors never change the record. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_record_create(struct jsonl_record **record_out);

/* Releases the builder and its text. Accepts NULL. */
void jsonl_record_destroy(struct jsonl_record *record);

/* Opens an object. Inside an object the next call must be jsonl_key. Returns INVALID_ARGUMENT
 * for a NULL builder, a second top-level value, a value without a key, or a deeper nesting than
 * JSONL_MAX_DEPTH. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_begin_object(struct jsonl_record *record);

/* Closes the innermost object. Returns INVALID_ARGUMENT when the innermost container is not an
 * object or a key is still waiting for its value. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_end_object(struct jsonl_record *record);

/* Opens an array. Returns the same errors as jsonl_begin_object for placement and depth. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_begin_array(struct jsonl_record *record);

/* Closes the innermost array. Returns INVALID_ARGUMENT when the innermost container is not an
 * array. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_end_array(struct jsonl_record *record);

/* Writes a key of the innermost object. The key is a UTF-8 string and is escaped like a value.
 * Returns INVALID_ARGUMENT outside an object, after a key without a value, or for invalid text. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_key(struct jsonl_record *record, const char *key);

/* Writes an unsigned decimal integer as the next value. Returns INVALID_ARGUMENT for a misplaced
 * value. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_add_uint(struct jsonl_record *record,
                                                          uint64_t value);

/* Writes a signed decimal integer as the next value. Returns INVALID_ARGUMENT for a misplaced
 * value. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_add_int(struct jsonl_record *record,
                                                         int64_t value);

/* Writes a NUL-terminated UTF-8 string as the next value, escaping quotes, backslashes and
 * control bytes. Returns INVALID_ARGUMENT for NULL, invalid UTF-8, or a misplaced value. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_add_string(struct jsonl_record *record,
                                                            const char *value);

/* Writes the JSON literal `null` as the next value. Returns INVALID_ARGUMENT for a misplaced
 * value. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_add_null(struct jsonl_record *record);

/* Writes `key` and then an unsigned integer value. Equivalent to jsonl_key followed by
 * jsonl_add_uint. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_put_uint(struct jsonl_record *record,
                                                          const char *key, uint64_t value);

/* Writes `key` and then a signed integer value. Equivalent to jsonl_key followed by
 * jsonl_add_int. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_put_int(struct jsonl_record *record,
                                                         const char *key, int64_t value);

/* Writes `key` and then a string value. Equivalent to jsonl_key followed by jsonl_add_string. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_put_string(struct jsonl_record *record,
                                                            const char *key, const char *value);

/* Writes `key` and then `null`. Equivalent to jsonl_key followed by jsonl_add_null. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_put_null(struct jsonl_record *record,
                                                          const char *key);

/* Writes the finished record, followed by one LF, to `stream`. The record must hold exactly one
 * complete top-level value. Nothing is written on error. The caller owns and flushes `stream`.
 * Returns INVALID_ARGUMENT for NULL inputs or an incomplete record, and IO_ERROR when the
 * stream rejects the bytes. */
JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_write_line(const struct jsonl_record *record,
                                                            FILE *stream);

#endif
