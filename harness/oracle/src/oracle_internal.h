#ifndef ORACLE_INTERNAL_H
#define ORACLE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <oracle/oracle.h>

/* Sets the rule and the store status of `result`. */
void oracle_set_result(struct oracle_result *result, enum oracle_rule rule,
                       enum kv_status store_status);

/* Judges what one get of a tracked key returned, `observed_status` with `observed_value` and
 * `observed_length`, against the expected model. A present expected value must be read back
 * exactly, and an absent one must read as NOT_FOUND. A status other than OK, NOT_FOUND and
 * BUFFER_TOO_SMALL is STORE_ERROR with that status and no rule. A mismatch is VIOLATION with
 * `mismatch_rule` and the observed status. `expected_value` is a buffer of `value_capacity_bytes`
 * that receives the expected value. Returns OK, VIOLATION, STORE_ERROR or INVALID_ARGUMENT. */
ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_judge_key(const struct ref_model *expected, const uint8_t *key, size_t key_length_bytes,
                 bool expected_present, uint8_t *expected_value, size_t value_capacity_bytes,
                 enum kv_status observed_status, const uint8_t *observed_value,
                 size_t observed_length, enum oracle_rule mismatch_rule,
                 struct oracle_result *result);

/* Reads every key that `before` or `after` tracks once, the keys of `before` in its order and then
 * the keys that only `after` tracks, and judges that one set of reads against `before` and, when
 * it differs from `before`, against `after`. A read that fails does not stop the reading; it is the
 * STORE_ERROR of the first model whose judgement reaches the key. Returns OK when the reads match
 * one of the states, VIOLATION with `mismatch_rule` and the status of the key that differs from the
 * after state, STORE_ERROR, NO_MEMORY or INVALID_ARGUMENT. On OK the rule is NONE and the store
 * status OK. */
ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_either_state(const struct kv_store *store, const struct ref_model *before,
                          const struct ref_model *after, enum oracle_rule mismatch_rule,
                          struct oracle_result *result_out);

#endif
