#ifndef ORACLE_ORACLE_H
#define ORACLE_ORACLE_H

#include <stddef.h>
#include <stdint.h>

#include <kvapi/kvapi.h>
#include <refmodel/refmodel.h>

#if defined(__GNUC__) || defined(__clang__)
#define ORACLE_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define ORACLE_WARN_UNUSED_RESULT
#endif

enum oracle_status {
    ORACLE_STATUS_OK = 0,
    ORACLE_STATUS_VIOLATION = 1,
    ORACLE_STATUS_INVALID_ARGUMENT = -1,
    ORACLE_STATUS_NO_MEMORY = -2,
    ORACLE_STATUS_STORE_ERROR = -3
};

enum oracle_rule {
    ORACLE_RULE_NONE = 0,
    ORACLE_RULE_CONFIRMED_WRITE_MISSING = 1,
    ORACLE_RULE_GHOST_VALUE = 2,
    ORACLE_RULE_CUT_PARTIAL_VALUE = 3,
    ORACLE_RULE_DELETED_KEY_RESURRECTED = 4,
    ORACLE_RULE_RECOVERY_NOT_WRITABLE = 5,
    ORACLE_RULE_MOUNT_DIVERGENCE = 6,
    ORACLE_RULE_TRANSACTION_PARTIAL = 7
};

struct oracle_result {
    enum oracle_rule rule;
    enum kv_status store_status;
};

/* Returns the name of `rule` as the records write it, such as "ghost_value": lower case, a static
 * string. Returns NULL for NONE and for a value that names no rule. */
const char *oracle_rule_name(enum oracle_rule rule);

/* Returns the name that a record writes for a check that ended with `status` and no verdict, a
 * static string: "store_error_during_check" for STORE_ERROR, a call of the store that failed during
 * the check, a result of the library; "oracle_check_not_run" for INVALID_ARGUMENT and NO_MEMORY, a
 * check that could not run, which says nothing about the store. Returns NULL for OK, VIOLATION and
 * a value that is no status. */
const char *oracle_failure_rule_name(enum oracle_status status);

/* Compares every tracked key with the expected model. A present expected value must match exactly;
 * a stored value longer than the model's largest value is a mismatch. Tracked absent keys must
 * remain absent. Returns VIOLATION with the failed rule, STORE_ERROR, NO_MEMORY, or
 * INVALID_ARGUMENT. On OK the rule is NONE. */
ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_committed_state(const struct kv_store *store, const struct ref_model *expected,
                             struct oracle_result *result_out);

/* Accepts exactly the complete `before` or `after` state after one interrupted update, compared as
 * by oracle_check_committed_state. The models must differ only at `key`. The check judges one
 * observation: it reads each key that either model tracks once, the keys of `before` in their order
 * and then the keys that only `after` tracks, and compares that one set of reads with `before` and
 * with `after`. A key whose repeated reads would differ is judged on its single read. A read that
 * fails is a STORE_ERROR when the comparison with a state reaches its key. Returns VIOLATION with
 * CUT_PARTIAL_VALUE, STORE_ERROR, NO_MEMORY, or INVALID_ARGUMENT. On OK the rule is NONE and the
 * store status OK. */
ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_cut_atomicity(const struct kv_store *store, const struct ref_model *before,
                           const struct ref_model *after, const uint8_t *key,
                           size_t key_length_bytes, struct oracle_result *result_out);

/* Accepts exactly the complete `before` or `after` state after one interrupted group of changes,
 * such as the commit of a transaction, compared as by oracle_check_committed_state. The models
 * track the same keys and may differ at any of them. The check judges one observation as
 * oracle_check_cut_atomicity does: each tracked key is read once, and that one set of reads is
 * compared with `before` and with `after`. Returns VIOLATION with TRANSACTION_PARTIAL, STORE_ERROR,
 * NO_MEMORY, or INVALID_ARGUMENT. On OK the rule is NONE and the store status OK. */
ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_group_atomicity(const struct kv_store *store, const struct ref_model *before,
                             const struct ref_model *after, struct oracle_result *result_out);

/* Checks that a key never written by the workload has no value. Returns VIOLATION with GHOST_VALUE,
 * STORE_ERROR, or INVALID_ARGUMENT. */
ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_never_written_absent(const struct kv_store *store, const uint8_t *key,
                                  size_t key_length_bytes, struct oracle_result *result_out);

/* Checks that a deleted key remains absent after recovery. Returns VIOLATION with
 * DELETED_KEY_RESURRECTED, STORE_ERROR, or INVALID_ARGUMENT. */
ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_deleted_absent(const struct kv_store *store, const uint8_t *key,
                            size_t key_length_bytes, struct oracle_result *result_out);

/* Writes, reads, and removes a probe key after recovery. The probe key is one that the workload
 * never wrote, so a value under it is VIOLATION with GHOST_VALUE, and nothing is written. The probe
 * value holds at least one byte, as kvapi requires. Returns VIOLATION with GHOST_VALUE or
 * RECOVERY_NOT_WRITABLE, STORE_ERROR, NO_MEMORY, or INVALID_ARGUMENT. Except for INVALID_ARGUMENT,
 * every return sets `result_out`. */
ORACLE_WARN_UNUSED_RESULT enum oracle_status oracle_check_writable_after_recovery(
    const struct kv_store *store, const uint8_t *probe_key, size_t probe_key_length_bytes,
    const uint8_t *probe_value, size_t probe_value_length_bytes, struct oracle_result *result_out);

/* Compares mount contents across the expected model's tracked key universe. A value longer than the
 * universe's largest value differs from one that fits; two such values cannot be compared, which is
 * STORE_ERROR with BUFFER_TOO_SMALL. Returns VIOLATION with MOUNT_DIVERGENCE, STORE_ERROR,
 * NO_MEMORY, or INVALID_ARGUMENT. */
ORACLE_WARN_UNUSED_RESULT enum oracle_status oracle_check_mount_determinism(
    const struct kv_store *first_mount, const struct kv_store *second_mount,
    const struct ref_model *key_universe, struct oracle_result *result_out);

#endif
