#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <oracle/oracle.h>

#include "sample_internal.h"

#define RECOVERY_ORACLE_FAILURE "oracle_execution_failed"
#define RECOVERY_PASS_DETAILS                                                                      \
    "recovered store passes the state check, mount determinism and the probe"

/* The generation of the probe key's value. */
#define RECOVERY_PROBE_GENERATION 1U

/* Applies the state check of `check` to the live instance and sets the rule and the details. */
static void recovery_check_state(const struct maintenance_executor *executor,
                                 const struct maintenance_recovery_check *check,
                                 const struct ref_model *before, const struct ref_model *after,
                                 const char **rule_out, const char **details_out)
{
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    enum oracle_status status = ORACLE_STATUS_OK;

    switch (check->state) {
    case MAINTENANCE_RECOVERY_KEY_ATOMIC:
        status = oracle_check_cut_atomicity(&executor->store, before, after, check->key,
                                            check->key_length, &result);
        break;
    case MAINTENANCE_RECOVERY_GROUP_ATOMIC:
        status = oracle_check_group_atomicity(&executor->store, before, after, &result);
        break;
    case MAINTENANCE_RECOVERY_COMMITTED:
    default:
        status = oracle_check_committed_state(&executor->store, before, &result);
        break;
    }
    *rule_out = NULL;
    *details_out = RECOVERY_PASS_DETAILS;
    if (status == ORACLE_STATUS_VIOLATION) {
        *rule_out =
            check->override_rule != NULL ? check->override_rule : oracle_rule_name(result.rule);
        *details_out = check->violation_details;
    } else if (status != ORACLE_STATUS_OK) {
        *rule_out = RECOVERY_ORACLE_FAILURE;
        *details_out = "oracle could not compare the recovered state";
    }
}

/* Copies into `copy` the value that the live instance returns for `key`. An absent key stays
 * absent, and a read that fails sets the rule. */
static enum maintenance_status recovery_copy_value(const struct maintenance_executor *executor,
                                                   const uint8_t *key, size_t key_length,
                                                   struct ref_model *copy, const char **rule_out,
                                                   const char **details_out)
{
    uint8_t value[WL_VALUE_BYTES];
    size_t value_length = 0U;
    const enum kv_status status = executor->store.get(executor->store.context, key, key_length,
                                                      value, sizeof(value), &value_length);

    if (status == KV_STATUS_OK) {
        return ref_model_put(copy, key, key_length, value, value_length) == REF_STATUS_OK
                   ? MAINTENANCE_STATUS_OK
                   : MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    if (status != KV_STATUS_NOT_FOUND) {
        *rule_out = RECOVERY_ORACLE_FAILURE;
        *details_out = "oracle could not copy the value of the first mount";
    }
    return MAINTENANCE_STATUS_OK;
}

/* Copies into `copy` the value that the live instance returns for every key of `universe`. The
 * copy stops at the first key whose read fails, which sets the rule. */
static enum maintenance_status recovery_copy_values(const struct maintenance_executor *executor,
                                                    const struct ref_model *universe,
                                                    struct ref_model *copy, const char **rule_out,
                                                    const char **details_out)
{
    const size_t key_count = ref_model_known_key_count(universe);
    enum maintenance_status status = MAINTENANCE_STATUS_OK;

    for (size_t index = 0U;
         status == MAINTENANCE_STATUS_OK && *rule_out == NULL && index < key_count; ++index) {
        uint8_t key[WL_KEY_BYTES];
        size_t key_length = 0U;

        if (ref_model_key_at(universe, index, key, sizeof(key), &key_length, NULL) !=
            REF_STATUS_OK) {
            return MAINTENANCE_STATUS_DEVICE_ERROR;
        }
        status = recovery_copy_value(executor, key, key_length, copy, rule_out, details_out);
    }
    return status;
}

/* Replaces the live instance with a new one on the same flash and compares it with `copy`. A second
 * mount that fails after the first one succeeded is a divergence. */
static enum maintenance_status
recovery_compare_second_mount(struct maintenance_executor *executor, struct choice_driver *choices,
                              struct ref_model *copy, const struct ref_model *universe,
                              const char **rule_out, const char **details_out)
{
    executor->target->destroy(executor->adapter);
    executor->adapter = NULL;
    if (fsim_device_set_choice_driver(executor->device, choices) != FSIM_STATUS_OK ||
        executor->target->create(executor->device, &executor->adapter) != SCAN_STATUS_OK) {
        return MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    executor->store = executor->target->as_store(executor->adapter);
    if (executor->target->mount(executor->adapter) != SCAN_STATUS_OK) {
        *rule_out = oracle_rule_name(ORACLE_RULE_MOUNT_DIVERGENCE);
        *details_out = "second cold mount failed after the first one succeeded";
        return MAINTENANCE_STATUS_OK;
    }
    const struct kv_store first_mount = ref_model_as_store(copy);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status status =
        oracle_check_mount_determinism(&first_mount, &executor->store, universe, &result);
    if (status == ORACLE_STATUS_VIOLATION) {
        *rule_out = oracle_rule_name(result.rule);
        *details_out = "second cold mount differs from the first";
    } else if (status != ORACLE_STATUS_OK) {
        *rule_out = RECOVERY_ORACLE_FAILURE;
        *details_out = "oracle could not compare the two mounts";
    }
    return MAINTENANCE_STATUS_OK;
}

/* Reports whether the live instance holds at least the full-store threshold `full_key_count` keys
 * of `universe`, a store that may refuse a new key or a deletion. The threshold is the declared key
 * limit or the fewest live keys (at least one) at a refused put or delete of the uncut run,
 * whichever is smaller, and 0 excuses nothing. A read that fails counts the key as absent. */
static bool recovery_store_is_full(const struct maintenance_executor *executor,
                                   const struct ref_model *universe, size_t full_key_count)
{
    const size_t key_count = ref_model_known_key_count(universe);
    size_t live_count = 0U;

    for (size_t index = 0U; full_key_count > 0U && index < key_count; ++index) {
        uint8_t key[WL_KEY_BYTES];
        uint8_t value[WL_VALUE_BYTES];
        size_t key_length = 0U;
        size_t value_length = 0U;

        if (ref_model_key_at(universe, index, key, sizeof(key), &key_length, NULL) ==
                REF_STATUS_OK &&
            executor->store.get(executor->store.context, key, key_length, value, sizeof(value),
                                &value_length) == KV_STATUS_OK) {
            ++live_count;
        }
    }
    return full_key_count > 0U && live_count >= full_key_count;
}

/* The probe's first read applies the never-written rule to the probe key, whose id is the key
 * count. A full store may refuse the probe's new key with NO_SPACE. */
static enum maintenance_status recovery_check_probe(const struct maintenance_executor *executor,
                                                    const struct ref_model *universe,
                                                    size_t full_key_count, const char **rule_out,
                                                    const char **details_out)
{
    uint8_t probe_key[WL_KEY_BYTES];
    uint8_t probe_value[WL_VALUE_BYTES];
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    if (wl_encode_key(executor->key_count, probe_key) != WL_STATUS_OK ||
        wl_encode_value(executor->key_count, RECOVERY_PROBE_GENERATION, probe_value) !=
            WL_STATUS_OK) {
        return MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    const enum oracle_status status = oracle_check_writable_after_recovery(
        &executor->store, probe_key, sizeof(probe_key), probe_value, sizeof(probe_value), &result);
    if (status == ORACLE_STATUS_VIOLATION && result.rule == ORACLE_RULE_RECOVERY_NOT_WRITABLE &&
        result.store_status == KV_STATUS_NO_SPACE &&
        recovery_store_is_full(executor, universe, full_key_count)) {
        return MAINTENANCE_STATUS_OK;
    }
    if (status == ORACLE_STATUS_VIOLATION) {
        *rule_out = oracle_rule_name(result.rule);
        *details_out = result.rule == ORACLE_RULE_GHOST_VALUE
                           ? "never-written probe key has a value after recovery"
                           : "store could not write, read back and remove the probe key";
    } else if (status != ORACLE_STATUS_OK) {
        *rule_out = RECOVERY_ORACLE_FAILURE;
        *details_out = "oracle could not run the write probe";
    }
    return MAINTENANCE_STATUS_OK;
}

/* Mount determinism with one instance at a time: the first instance's values are copied before the
 * instance is destroyed. */
static enum maintenance_status recovery_check_second_mount(struct maintenance_executor *executor,
                                                           struct choice_driver *choices,
                                                           const struct ref_model *universe,
                                                           const char **rule_out,
                                                           const char **details_out)
{
    struct ref_model *copy = NULL;

    if (ref_model_create(ref_model_known_key_count(universe), WL_KEY_BYTES, WL_VALUE_BYTES,
                         &copy) != REF_STATUS_OK) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    }
    enum maintenance_status status =
        recovery_copy_values(executor, universe, copy, rule_out, details_out);
    if (status == MAINTENANCE_STATUS_OK && *rule_out == NULL) {
        status =
            recovery_compare_second_mount(executor, choices, copy, universe, rule_out, details_out);
    }
    ref_model_destroy(copy);
    return status;
}

enum maintenance_status
maintenance_check_recovery(struct maintenance_executor *executor, struct choice_driver *choices,
                           const struct maintenance_recovery_check *check,
                           const struct ref_model *before, const struct ref_model *after,
                           size_t full_key_count, const char **rule_out, const char **details_out)
{
    recovery_check_state(executor, check, before, after, rule_out, details_out);
    if (*rule_out != NULL) {
        return MAINTENANCE_STATUS_OK;
    }
    enum maintenance_status status =
        recovery_check_second_mount(executor, choices, before, rule_out, details_out);
    if (status == MAINTENANCE_STATUS_OK && *rule_out == NULL) {
        status = recovery_check_probe(executor, before, full_key_count, rule_out, details_out);
    }
    return status;
}
