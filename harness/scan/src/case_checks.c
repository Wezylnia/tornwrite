#include <oracle/oracle.h>
#include <scan/deferred_case.h>

#include "scan_internal.h"

static const char *scan_rule_name(enum oracle_rule rule)
{
    switch (rule) {
    case ORACLE_RULE_CONFIRMED_WRITE_MISSING:
        return "confirmed_write_missing";
    case ORACLE_RULE_GHOST_VALUE:
        return "ghost_value";
    case ORACLE_RULE_CUT_PARTIAL_VALUE:
        return "cut_partial_value";
    case ORACLE_RULE_DELETED_KEY_RESURRECTED:
        return "deleted_key_resurrected";
    case ORACLE_RULE_RECOVERY_NOT_WRITABLE:
        return "recovery_not_writable";
    case ORACLE_RULE_MOUNT_DIVERGENCE:
        return "mount_divergence";
    case ORACLE_RULE_NONE:
    default:
        return NULL;
    }
}

static enum oracle_status scan_apply_state_rule(const struct scan_case *scan_case,
                                                enum scan_state_rule state_rule,
                                                struct oracle_result *result_out)
{
    const struct kv_store store = scan_case_store(scan_case);
    if (state_rule == SCAN_STATE_AFTER) {
        return oracle_check_committed_state(&store, scan_case->after, result_out);
    }
    return oracle_check_cut_atomicity(&store, scan_case->before, scan_case->after, scan_case->key,
                                      sizeof(scan_case->key), result_out);
}

/* Copies the value that the live instance returns for `key` into `copy`; an absent key stays
 * absent. A get that ends with another status is recorded as an oracle failure. */
static enum scan_status scan_copy_instance_value(const struct scan_case *scan_case,
                                                 const uint8_t *key, size_t key_length,
                                                 struct ref_model *copy, const char **rule_out,
                                                 const char **details_out)
{
    const struct kv_store store = scan_case_store(scan_case);
    uint8_t value[WL_VALUE_BYTES];
    size_t value_length = 0U;
    const enum kv_status get_status =
        store.get(store.context, key, key_length, value, sizeof(value), &value_length);
    if (get_status == KV_STATUS_NOT_FOUND) {
        return SCAN_STATUS_OK;
    }
    if (get_status != KV_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not copy the value of the first mount";
        return SCAN_STATUS_OK;
    }
    return ref_model_put(copy, key, key_length, value, value_length) == REF_STATUS_OK
               ? SCAN_STATUS_OK
               : SCAN_STATUS_DEVICE_ERROR;
}

/* Copies into `copy` the value that the live instance returns for every key of the case's models:
 * the workload key and, after a preload, the filler key. The copy stops at the first key that
 * records an oracle failure. */
static enum scan_status scan_copy_instance_values(const struct scan_case *scan_case,
                                                  struct ref_model *copy, const char **rule_out,
                                                  const char **details_out)
{
    const size_t key_count = ref_model_known_key_count(scan_case->before);
    enum scan_status status = SCAN_STATUS_OK;
    for (size_t index = 0U; status == SCAN_STATUS_OK && *rule_out == NULL && index < key_count;
         ++index) {
        uint8_t key[WL_KEY_BYTES];
        size_t key_length = 0U;
        if (ref_model_key_at(scan_case->before, index, key, sizeof(key), &key_length, NULL) !=
            REF_STATUS_OK) {
            return SCAN_STATUS_DEVICE_ERROR;
        }
        status = scan_copy_instance_value(scan_case, key, key_length, copy, rule_out, details_out);
    }
    return status;
}

/* Replaces the live instance with a new one on the same flash and compares the new instance with
 * `copy`. A second mount that fails after the first one succeeded is a divergence. */
static enum scan_status scan_compare_second_mount(struct scan_case *scan_case,
                                                  struct choice_driver *choices,
                                                  struct ref_model *copy, const char **rule_out,
                                                  const char **details_out)
{
    scan_destroy_adapter(scan_case);
    if (scan_create_adapter(scan_case, choices) != SCAN_STATUS_OK ||
        scan_case_mount(scan_case) != SCAN_STATUS_OK) {
        *rule_out = scan_rule_name(ORACLE_RULE_MOUNT_DIVERGENCE);
        *details_out = "second cold mount failed after the first one succeeded";
        return SCAN_STATUS_OK;
    }
    const struct kv_store first_mount = ref_model_as_store(copy);
    const struct kv_store second_mount = scan_case_store(scan_case);
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status = oracle_check_mount_determinism(
        &first_mount, &second_mount, scan_case->before, &oracle_result);
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = "second cold mount differs from the first";
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not compare the two mounts";
    }
    return SCAN_STATUS_OK;
}

/* Calls the checkpoint of a deferred run with the flash digest and with the value that the first
 * instance returned, which `copy` holds. `*continue_out` takes the checkpoint's answer. */
static enum scan_status scan_call_checkpoint(const struct scan_case *scan_case,
                                             struct ref_model *copy, bool *continue_out)
{
    uint64_t flash_digest = 0U;
    if (fsim_device_get_state_digest(scan_case->device, &flash_digest) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const struct kv_store copied = ref_model_as_store(copy);
    uint8_t value[WL_VALUE_BYTES] = {0U};
    size_t value_length = 0U;
    const enum kv_status get_status =
        copied.get(copied.context, scan_case->key, sizeof(scan_case->key), value, sizeof(value),
                   &value_length);
    if (get_status != KV_STATUS_OK && get_status != KV_STATUS_NOT_FOUND) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *continue_out =
        scan_case->checkpoint->continue_case(scan_case->checkpoint->context, flash_digest, value,
                                             value_length, get_status == KV_STATUS_OK);
    return SCAN_STATUS_OK;
}

/* Records that the checkpoint is reached, with the device's operation count at that point. */
static enum scan_status scan_mark_checkpoint(struct scan_case *scan_case)
{
    struct fsim_stats stats = {0};
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    scan_case->checkpoint_reached = true;
    scan_case->operations_at_checkpoint = stats.operation_count;
    return SCAN_STATUS_OK;
}

/* Settles the read unstable bytes of the device when the checkpoint asks for it, and counts them.
 */
static enum scan_status scan_settle_at_checkpoint(struct scan_case *scan_case)
{
    if (!scan_case->checkpoint->settle_read_unstable_bytes) {
        return SCAN_STATUS_OK;
    }
    size_t settled_count = 0U;
    if (fsim_device_settle_read_unstable_bytes(scan_case->device, &settled_count) !=
        FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    scan_case->settled_byte_count = settled_count;
    return SCAN_STATUS_OK;
}

/* Destroys the first instance. A deferred run then settles the unstable bytes that its checkpoint
 * asks to settle and lets the checkpoint stop the case before the second cold mount; otherwise the
 * second mount and its comparison run as usual. */
static enum scan_status scan_continue_after_copy(struct scan_case *scan_case,
                                                 struct choice_driver *choices,
                                                 struct ref_model *copy, const char **rule_out,
                                                 const char **details_out)
{
    scan_destroy_adapter(scan_case);
    bool continue_case = true;
    if (scan_case->checkpoint != NULL) {
        enum scan_status status = scan_mark_checkpoint(scan_case);
        if (status == SCAN_STATUS_OK) {
            status = scan_settle_at_checkpoint(scan_case);
        }
        if (status == SCAN_STATUS_OK) {
            status = scan_call_checkpoint(scan_case, copy, &continue_case);
        }
        if (status != SCAN_STATUS_OK) {
            return status;
        }
    }
    if (!continue_case) {
        scan_case->stopped = true;
        return SCAN_STATUS_OK;
    }
    return scan_compare_second_mount(scan_case, choices, copy, rule_out, details_out);
}

/* Mount determinism with one instance at a time: the first instance's values are copied before the
 * instance is destroyed. */
static enum scan_status scan_check_second_mount(struct scan_case *scan_case,
                                                struct choice_driver *choices,
                                                const char **rule_out, const char **details_out)
{
    struct ref_model *copy = NULL;
    if (ref_model_create(ref_model_known_key_count(scan_case->before), WL_KEY_BYTES, WL_VALUE_BYTES,
                         &copy) != REF_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    enum scan_status status = scan_copy_instance_values(scan_case, copy, rule_out, details_out);
    if (status == SCAN_STATUS_OK && *rule_out == NULL) {
        status = scan_continue_after_copy(scan_case, choices, copy, rule_out, details_out);
    }
    ref_model_destroy(copy);
    return status;
}

/* Reports whether the live instance holds at least `full_key_count` keys of the case's models, a
 * store that may refuse a new key. A get that fails counts the key as absent. */
static bool scan_store_is_full(const struct scan_case *scan_case)
{
    const struct kv_store store = scan_case_store(scan_case);
    const size_t key_count = ref_model_known_key_count(scan_case->before);
    size_t live_count = 0U;

    for (size_t index = 0U; scan_case->full_key_count > 0U && index < key_count; ++index) {
        uint8_t key[WL_KEY_BYTES];
        uint8_t value[WL_VALUE_BYTES];
        size_t key_length = 0U;
        size_t value_length = 0U;

        if (ref_model_key_at(scan_case->before, index, key, sizeof(key), &key_length, NULL) ==
                REF_STATUS_OK &&
            store.get(store.context, key, key_length, value, sizeof(value), &value_length) ==
                KV_STATUS_OK) {
            ++live_count;
        }
    }
    return scan_case->full_key_count > 0U && live_count >= scan_case->full_key_count;
}

/* The probe's first read applies the never-written rule to the probe key. A full store may refuse
 * the probe's new key with NO_SPACE. */
static void scan_check_write_probe(const struct scan_case *scan_case, const char **rule_out,
                                   const char **details_out)
{
    const struct kv_store store = scan_case_store(scan_case);
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status = oracle_check_writable_after_recovery(
        &store, scan_case->probe_key, sizeof(scan_case->probe_key), scan_case->probe_value,
        sizeof(scan_case->probe_value), &oracle_result);
    if (oracle_status == ORACLE_STATUS_VIOLATION &&
        oracle_result.rule == ORACLE_RULE_RECOVERY_NOT_WRITABLE &&
        oracle_result.store_status == KV_STATUS_NO_SPACE && scan_store_is_full(scan_case)) {
        return;
    }
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = oracle_result.rule == ORACLE_RULE_GHOST_VALUE
                           ? "never-written probe key has a value after recovery"
                           : "store could not write, read back and remove the probe key";
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not run the write probe";
    }
}

void scan_check_state_alone(const struct scan_case *scan_case, enum scan_state_rule state_rule,
                            const struct scan_check_details *details, const char **rule_out,
                            const char **details_out)
{
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status =
        scan_apply_state_rule(scan_case, state_rule, &oracle_result);
    *rule_out = NULL;
    *details_out = details->pass;
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = details->violation;
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = details->oracle_failure;
    }
}

enum scan_status scan_check_case_state(struct scan_case *scan_case, struct choice_driver *choices,
                                       enum scan_state_rule state_rule,
                                       const struct scan_check_details *details,
                                       const char **rule_out, const char **details_out)
{
    scan_check_state_alone(scan_case, state_rule, details, rule_out, details_out);
    if (*rule_out != NULL) {
        return SCAN_STATUS_OK;
    }
    const enum scan_status status =
        scan_check_second_mount(scan_case, choices, rule_out, details_out);
    if (status == SCAN_STATUS_OK && *rule_out == NULL && !scan_case->stopped) {
        scan_check_write_probe(scan_case, rule_out, details_out);
    }
    return status;
}
