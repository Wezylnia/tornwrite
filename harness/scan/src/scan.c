#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/trace.h>
#include <oracle/oracle.h>
#include <refmodel/refmodel.h>
#include <scan/record.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <workload/workload.h>

enum {
    SCAN_VALUE_OLD_GENERATION = 1,
    SCAN_VALUE_NEW_GENERATION = 2,
    SCAN_KEY_CAPACITY = 1,
    SCAN_BITS_PER_BYTE = 8,
    SCAN_WRITE_CHOICE_CAPACITY = 65536,
    SCAN_INITIAL_TRACE_CAPACITY = 64
};

/* One campaign: the library under test and the flash geometry it runs on. */
struct scan_campaign {
    const struct scan_target *target;
    struct fsim_geometry geometry;
};

/* One flash operation of the uninterrupted update, in completion order. */
struct scan_update_operation {
    enum fsim_trace_operation kind;
    uint64_t address_bytes;
};

/* The operations of the uninterrupted update. The campaign arms torn faults only on operations of
 * a matching kind, so each entry decides which targets exist. */
struct scan_update_trace {
    struct scan_update_operation *operations;
    size_t count;
    size_t capacity;
    bool growth_failed;
};

struct scan_case {
    struct fsim_device *device;
    const struct scan_target *target;
    struct fsim_geometry geometry;
    void *adapter;
    struct ref_model *before;
    struct ref_model *after;
    uint8_t key[WL_KEY_BYTES];
    uint8_t old_value[WL_VALUE_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
    uint64_t base_operation_count;
};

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

static void scan_destroy_adapter(struct scan_case *scan_case)
{
    if (scan_case->adapter != NULL) {
        scan_case->target->destroy(scan_case->adapter);
        scan_case->adapter = NULL;
    }
}

static struct kv_store scan_case_store(const struct scan_case *scan_case)
{
    return scan_case->target->as_store(scan_case->adapter);
}

static enum scan_status scan_case_mount(const struct scan_case *scan_case)
{
    return scan_case->target->mount(scan_case->adapter);
}

static void scan_case_destroy(struct scan_case *scan_case)
{
    scan_destroy_adapter(scan_case);
    fsim_device_destroy(scan_case->device);
    ref_model_destroy(scan_case->after);
    ref_model_destroy(scan_case->before);
    memset(scan_case, 0, sizeof(*scan_case));
}

static enum scan_status scan_case_mount_empty(const struct scan_campaign *campaign,
                                              struct choice_driver *choices,
                                              struct scan_case *scan_case)
{
    scan_case->target = campaign->target;
    scan_case->geometry = campaign->geometry;
    const enum fsim_status fsim_status =
        fsim_device_create(&campaign->geometry, &fsim_profile_generic_nor, &scan_case->device);
    if (fsim_status != FSIM_STATUS_OK) {
        return fsim_status == FSIM_STATUS_NO_MEMORY ? SCAN_STATUS_NO_MEMORY
                                                    : SCAN_STATUS_DEVICE_ERROR;
    }
    if (fsim_device_set_choice_driver(scan_case->device, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (campaign->target->create(scan_case->device, &scan_case->adapter) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (campaign->target->format_and_mount(scan_case->adapter) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_case_create(const struct scan_campaign *campaign, uint64_t seed,
                                         struct choice_driver *choices, struct scan_case *scan_case)
{
    enum scan_status status = scan_case_mount_empty(campaign, choices, scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    const uint32_t key_id = (uint32_t)(seed ^ (seed >> 32U));
    if (ref_model_create(SCAN_KEY_CAPACITY, WL_KEY_BYTES, WL_VALUE_BYTES, &scan_case->before) !=
            REF_STATUS_OK ||
        ref_model_create(SCAN_KEY_CAPACITY, WL_KEY_BYTES, WL_VALUE_BYTES, &scan_case->after) !=
            REF_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    if (wl_encode_key(key_id, scan_case->key) != WL_STATUS_OK ||
        wl_encode_value(key_id, SCAN_VALUE_OLD_GENERATION, scan_case->old_value) != WL_STATUS_OK ||
        wl_encode_value(key_id, SCAN_VALUE_NEW_GENERATION, scan_case->new_value) != WL_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (ref_model_put(scan_case->before, scan_case->key, sizeof(scan_case->key),
                      scan_case->old_value, sizeof(scan_case->old_value)) != REF_STATUS_OK ||
        ref_model_put(scan_case->after, scan_case->key, sizeof(scan_case->key),
                      scan_case->new_value, sizeof(scan_case->new_value)) != REF_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const struct kv_store store = scan_case_store(scan_case);
    if (store.put(store.context, scan_case->key, sizeof(scan_case->key), scan_case->old_value,
                  sizeof(scan_case->old_value)) != KV_STATUS_OK) {
        return SCAN_STATUS_IO_ERROR;
    }
    struct fsim_stats stats = {0U, 0U};
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    scan_case->base_operation_count = stats.operation_count;
    return SCAN_STATUS_OK;
}

static enum scan_status scan_case_update(struct scan_case *scan_case)
{
    const struct kv_store store = scan_case_store(scan_case);
    return store.put(store.context, scan_case->key, sizeof(scan_case->key), scan_case->new_value,
                     sizeof(scan_case->new_value)) == KV_STATUS_OK
               ? SCAN_STATUS_OK
               : SCAN_STATUS_IO_ERROR;
}

/* Applies the new value to a case whose flash may be cut. A rejected update is an error unless a
 * power cut interrupted it. */
static enum scan_status scan_apply_update(struct scan_case *scan_case)
{
    const enum scan_status update_status = scan_case_update(scan_case);
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return update_status != SCAN_STATUS_OK && !interrupted ? update_status : SCAN_STATUS_OK;
}

/* Appends one completed operation of the measured update. Operations complete in index order, so
 * the order of observation gives each entry its index. */
static void scan_record_update_operation(void *context, uint64_t operation_index,
                                         enum fsim_trace_operation operation,
                                         uint64_t address_bytes, uint64_t length_bytes)
{
    (void)operation_index;
    (void)length_bytes;
    struct scan_update_trace *trace = context;
    if (trace->count == trace->capacity) {
        const size_t grown_capacity =
            trace->capacity == 0U ? SCAN_INITIAL_TRACE_CAPACITY : trace->capacity * 2U;
        struct scan_update_operation *grown =
            realloc(trace->operations, grown_capacity * sizeof(*grown));
        if (grown == NULL) {
            trace->growth_failed = true;
            return;
        }
        trace->operations = grown;
        trace->capacity = grown_capacity;
    }
    trace->operations[trace->count] = (struct scan_update_operation){
        .kind = operation,
        .address_bytes = address_bytes,
    };
    ++trace->count;
}

/* Runs the update once without a fault and records its operations in `trace_out`. The caller frees
 * `trace_out->operations` in every case. */
static enum scan_status scan_measure_update(const struct scan_campaign *campaign, uint64_t seed,
                                            struct scan_update_trace *trace_out)
{
    struct scan_case scan_case = {0};
    enum scan_status status = scan_case_create(campaign, seed, NULL, &scan_case);
    if (status != SCAN_STATUS_OK) {
        scan_case_destroy(&scan_case);
        return status;
    }
    if (fsim_device_set_operation_observer(scan_case.device, scan_record_update_operation,
                                           trace_out) != FSIM_STATUS_OK) {
        scan_case_destroy(&scan_case);
        return SCAN_STATUS_DEVICE_ERROR;
    }
    status = scan_case_update(&scan_case);
    if (status == SCAN_STATUS_OK && trace_out->growth_failed) {
        status = SCAN_STATUS_NO_MEMORY;
    }
    if (status == SCAN_STATUS_OK && trace_out->count == 0U) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    scan_case_destroy(&scan_case);
    return status;
}

static enum scan_status scan_write_record(const struct scan_campaign *campaign, FILE *stream,
                                          uint64_t seed, uint64_t cut_index,
                                          enum scan_fault_model fault,
                                          const struct choice_driver *choices,
                                          const char *violation_rule, const char *details,
                                          struct scan_summary *summary)
{
    const uint32_t *choice_values = NULL;
    size_t choice_count = 0U;
    if (choices != NULL &&
        choice_get_recorded(choices, &choice_values, &choice_count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (summary->record_count == UINT64_MAX ||
        (violation_rule != NULL && summary->violation_count == UINT64_MAX)) {
        return SCAN_STATUS_COUNTER_OVERFLOW;
    }
    const struct scan_record record = {.library = campaign->target->name,
                                       .workload_seed = seed,
                                       .cut_operation_index = cut_index,
                                       .fault_model = fault,
                                       .choice_sequence = choice_values,
                                       .choice_count = choice_count,
                                       .violation_rule = violation_rule,
                                       .details = details};
    const enum scan_status write_status = scan_record_write(stream, &record);
    if (write_status != SCAN_STATUS_OK) {
        return write_status;
    }
    ++summary->record_count;
    if (violation_rule != NULL) {
        ++summary->violation_count;
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_check_uninterrupted(const struct scan_case *scan_case,
                                                 uint64_t target_operation_index,
                                                 const char **rule_out, const char **details_out)
{
    struct fsim_stats stats = {0U, 0U};
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (stats.operation_count < target_operation_index) {
        *details_out = "fault target was not a matching operation type or sector";
        return SCAN_STATUS_OK;
    }
    const struct kv_store store = scan_case_store(scan_case);
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status =
        oracle_check_committed_state(&store, scan_case->after, &oracle_result);
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = "uninterrupted update differs from the expected state";
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not compare uninterrupted update";
    } else {
        *details_out = "target operation completed without an interruption; update committed";
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_check_interrupted(const struct scan_case *scan_case,
                                               const char **rule_out, const char **details_out)
{
    const struct kv_store store = scan_case_store(scan_case);
    if (store.reopen(store.context) != KV_STATUS_OK) {
        *rule_out = "recovery_mount_failed";
        *details_out = "library did not mount after interruption";
        return SCAN_STATUS_OK;
    }
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status =
        oracle_check_cut_atomicity(&store, scan_case->before, scan_case->after, scan_case->key,
                                   sizeof(scan_case->key), &oracle_result);
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = "recovered state is neither complete update state";
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not compare recovered state";
    } else {
        *rule_out = NULL;
        *details_out = "recovered state matches a complete update state";
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_recover_and_check(const struct scan_case *scan_case,
                                               uint64_t target_operation_index, bool *triggered_out,
                                               const char **rule_out, const char **details_out)
{
    if (fsim_device_is_interrupted(scan_case->device, triggered_out) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return *triggered_out
               ? scan_check_interrupted(scan_case, rule_out, details_out)
               : scan_check_uninterrupted(scan_case, target_operation_index, rule_out, details_out);
}

static void scan_count_case(struct scan_summary *summary, enum scan_fault_model fault_model)
{
    switch (fault_model) {
    case SCAN_FAULT_CLEAN_CUT:
        ++summary->clean_cut_cases;
        break;
    case SCAN_FAULT_TORN_PROGRAM:
        ++summary->torn_program_cases;
        break;
    case SCAN_FAULT_TORN_ERASE:
        ++summary->torn_erase_cases;
        break;
    case SCAN_FAULT_WEAK_SECTOR:
    case SCAN_FAULT_INVALID:
    default:
        break;
    }
}

static enum scan_status scan_run_fault_target(const struct scan_campaign *campaign, FILE *stream,
                                              uint64_t seed, uint64_t target_operation_index,
                                              enum scan_fault_model fault_model,
                                              const struct choice_driver *choices,
                                              struct scan_case *scan_case,
                                              struct scan_summary *summary, bool record_untriggered)
{
    const enum scan_status update_status = scan_apply_update(scan_case);
    if (update_status != SCAN_STATUS_OK) {
        return update_status;
    }
    bool triggered = false;
    const char *rule = NULL;
    const char *details = NULL;
    enum scan_status status =
        scan_recover_and_check(scan_case, target_operation_index, &triggered, &rule, &details);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (!triggered && !record_untriggered) {
        ++summary->skipped_target_count;
        return SCAN_STATUS_OK;
    }
    status = scan_write_record(campaign, stream, seed, target_operation_index, fault_model, choices,
                               rule, details, summary);
    if (status == SCAN_STATUS_OK) {
        scan_count_case(summary, fault_model);
        if (!triggered) {
            ++summary->skipped_target_count;
        }
    }
    return status;
}

static enum scan_status scan_clean_target(const struct scan_campaign *campaign, FILE *stream,
                                          uint64_t seed, uint64_t offset, uint32_t phase,
                                          struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    const uint32_t phase_value = phase;
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_create_replay(&phase_value, 1U, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_case_create(campaign, seed, choices, &scan_case);
    const uint64_t cut_index = scan_case.base_operation_count + offset;
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_clean_cut(scan_case.device, cut_index, choices) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_run_fault_target(campaign, stream, seed, cut_index, SCAN_FAULT_CLEAN_CUT,
                                       choices, &scan_case, summary, true);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

static enum scan_status scan_torn_program_target(const struct scan_campaign *campaign, FILE *stream,
                                                 uint64_t seed, uint64_t offset,
                                                 struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_create_random(seed + offset, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_case_create(campaign, seed, choices, &scan_case);
    const uint64_t target_index = scan_case.base_operation_count + offset;
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_torn_program(scan_case.device, target_index, choices) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_run_fault_target(campaign, stream, seed, target_index,
                                       SCAN_FAULT_TORN_PROGRAM, choices, &scan_case, summary, true);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

static enum scan_status scan_torn_erase_target(const struct scan_campaign *campaign, FILE *stream,
                                               uint64_t seed, uint64_t offset, size_t sector,
                                               struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_create_random(seed + offset + sector, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_case_create(campaign, seed, choices, &scan_case);
    const uint64_t cut_index = scan_case.base_operation_count + offset;
    if (status == SCAN_STATUS_OK && fsim_device_arm_torn_erase(scan_case.device, cut_index, sector,
                                                               choices) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_run_fault_target(campaign, stream, seed, cut_index, SCAN_FAULT_TORN_ERASE,
                                       choices, &scan_case, summary, false);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

static enum scan_status scan_mark_all_sectors_weak(struct scan_case *scan_case,
                                                   struct choice_driver *choices)
{
    for (size_t sector = 0U; sector < scan_case->geometry.sector_count; ++sector) {
        struct fsim_stats stats = {0U, 0U};
        if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK ||
            fsim_device_arm_torn_erase(scan_case->device, stats.operation_count + 1U, sector,
                                       choices) != FSIM_STATUS_OK ||
            fsim_erase_sector(scan_case->device, sector) != FSIM_STATUS_POWER_CUT ||
            fsim_device_reopen(scan_case->device) != FSIM_STATUS_OK) {
            return SCAN_STATUS_DEVICE_ERROR;
        }
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_create_adapter(struct scan_case *scan_case,
                                            struct choice_driver *choices)
{
    if (fsim_device_set_choice_driver(scan_case->device, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return scan_case->target->create(scan_case->device, &scan_case->adapter);
}

static enum scan_status scan_mount_weak_device(struct scan_case *scan_case,
                                               struct choice_driver *choices)
{
    const enum scan_status status = scan_create_adapter(scan_case, choices);
    if (status != SCAN_STATUS_OK || scan_case_mount(scan_case) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_prepare_nested_case(const struct scan_campaign *campaign,
                                                 uint64_t seed, struct choice_driver *choices,
                                                 struct scan_case *scan_case)
{
    enum scan_status status = scan_case_create(campaign, seed, NULL, scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    const uint64_t cut_index = scan_case->base_operation_count + 1U;
    if (fsim_device_arm_clean_cut(scan_case->device, cut_index, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    status = scan_apply_update(scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK ||
        !interrupted) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    scan_destroy_adapter(scan_case);
    return fsim_device_reopen(scan_case->device) == FSIM_STATUS_OK ? SCAN_STATUS_OK
                                                                   : SCAN_STATUS_DEVICE_ERROR;
}

/* Restarts the library after a power cut: the old instance is dropped, the flash is reopened, and a
 * new instance mounts the image. */
static enum scan_status scan_restart_library(struct scan_case *scan_case,
                                             struct choice_driver *choices)
{
    scan_destroy_adapter(scan_case);
    if (fsim_device_reopen(scan_case->device) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const enum scan_status create_status = scan_create_adapter(scan_case, choices);
    if (create_status != SCAN_STATUS_OK) {
        return create_status;
    }
    return scan_case_mount(scan_case);
}

static enum scan_status scan_check_nested_mount(struct scan_case *scan_case,
                                                struct choice_driver *choices, uint64_t *target_out,
                                                const char **rule_out, const char **details_out)
{
    struct fsim_stats stats = {0U, 0U};
    if (scan_create_adapter(scan_case, choices) != SCAN_STATUS_OK ||
        fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *target_out = stats.operation_count + 1U;
    if (fsim_device_arm_clean_cut(scan_case->device, *target_out, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    /* An interrupted first mount may succeed or fail; the retry below decides the outcome. */
    (void)scan_case_mount(scan_case);
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (!interrupted) {
        *rule_out = "recovery_cut_not_observed";
        *details_out = "the scheduled recovery cut did not interrupt the first mount";
        return SCAN_STATUS_OK;
    }
    if (scan_restart_library(scan_case, choices) != SCAN_STATUS_OK) {
        *rule_out = "recovery_retry_mount_failed";
        *details_out = "library did not mount after the recovery interruption was cleared";
        return SCAN_STATUS_OK;
    }
    const struct kv_store store = scan_case_store(scan_case);
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status =
        oracle_check_cut_atomicity(&store, scan_case->before, scan_case->after, scan_case->key,
                                   sizeof(scan_case->key), &oracle_result);
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = "recovered state after a nested cut is neither complete update state";
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not compare state after a nested cut";
    } else {
        *rule_out = NULL;
        *details_out = "nested recovery cut interrupted first mount; retry restored atomic state";
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_nested_recovery_case(const struct scan_campaign *campaign,
                                                  FILE *stream, uint64_t seed,
                                                  struct scan_summary *summary)
{
    const uint32_t choices_sequence[2] = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    if (choice_create_replay(choices_sequence, 2U, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    enum scan_status status = scan_prepare_nested_case(campaign, seed, choices, &scan_case);
    uint64_t cut_index = 0U;
    const char *rule = NULL;
    const char *details = NULL;
    if (status == SCAN_STATUS_OK) {
        status = scan_check_nested_mount(&scan_case, choices, &cut_index, &rule, &details);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_write_record(campaign, stream, seed, cut_index, SCAN_FAULT_CLEAN_CUT, choices,
                                   rule, details, summary);
    }
    if (status == SCAN_STATUS_OK) {
        ++summary->nested_recovery_cases;
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

static enum scan_status scan_weak_sector_update(const struct scan_campaign *campaign, FILE *stream,
                                                uint64_t seed, const struct choice_driver *choices,
                                                struct scan_case *scan_case,
                                                struct scan_summary *summary)
{
    struct fsim_stats stats = {0U, 0U};
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const uint64_t write_index = stats.operation_count + 1U;
    const struct kv_store store = scan_case_store(scan_case);
    const enum kv_status put_status =
        store.put(store.context, scan_case->key, sizeof(scan_case->key), scan_case->new_value,
                  sizeof(scan_case->new_value));
    const char *rule = put_status == KV_STATUS_OK ? NULL : "weak_sector_update_failed";
    const char *details = put_status == KV_STATUS_OK ? "update committed with weak-sector choices"
                                                     : "update failed with weak sectors present";
    if (put_status == KV_STATUS_OK) {
        struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
        const enum oracle_status oracle_status =
            oracle_check_committed_state(&store, scan_case->after, &oracle_result);
        if (oracle_status == ORACLE_STATUS_VIOLATION) {
            rule = scan_rule_name(oracle_result.rule);
            details = "committed update differs from the expected state";
        } else if (oracle_status != ORACLE_STATUS_OK) {
            rule = "oracle_execution_failed";
            details = "oracle could not compare weak-sector result";
        }
    }
    const enum scan_status status =
        scan_write_record(campaign, stream, seed, write_index, SCAN_FAULT_WEAK_SECTOR, choices,
                          rule, details, summary);
    if (status == SCAN_STATUS_OK) {
        ++summary->weak_sector_cases;
    }
    return status;
}

/* Returns how many replay choices a weak-sector case may draw: one per flash bit for erase, plus
 * SCAN_WRITE_CHOICE_CAPACITY for writes. Returns INVALID_ARGUMENT when that count, or its
 * allocation size, does not fit in size_t. */
static enum scan_status scan_weak_choice_capacity(const struct fsim_geometry *geometry,
                                                  size_t *capacity_out)
{
    if (geometry->sector_size_bytes > SIZE_MAX / SCAN_BITS_PER_BYTE) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const size_t bits_per_sector = geometry->sector_size_bytes * SCAN_BITS_PER_BYTE;
    if (geometry->sector_count != 0U && bits_per_sector > SIZE_MAX / geometry->sector_count) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const size_t erase_choice_count = bits_per_sector * geometry->sector_count;
    if (erase_choice_count > SIZE_MAX - SCAN_WRITE_CHOICE_CAPACITY) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const size_t choice_capacity = erase_choice_count + SCAN_WRITE_CHOICE_CAPACITY;
    if (choice_capacity > SIZE_MAX / sizeof(uint32_t)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *capacity_out = choice_capacity;
    return SCAN_STATUS_OK;
}

static enum scan_status scan_weak_sector_case(const struct scan_campaign *campaign, FILE *stream,
                                              uint64_t seed, size_t choice_capacity,
                                              struct scan_summary *summary)
{
    uint32_t *choice_values = malloc(choice_capacity * sizeof(*choice_values));
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_values == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    for (size_t index = 0U; index < choice_capacity; ++index) {
        choice_values[index] = 1U;
    }
    if (choice_create_replay(choice_values, choice_capacity, &choices) != CHOICE_STATUS_OK) {
        free(choice_values);
        return SCAN_STATUS_NO_MEMORY;
    }
    free(choice_values);
    status = scan_case_create(campaign, seed, NULL, &scan_case);
    if (status != SCAN_STATUS_OK) {
        goto cleanup;
    }
    scan_destroy_adapter(&scan_case);
    status = scan_mark_all_sectors_weak(&scan_case, choices);
    if (status != SCAN_STATUS_OK) {
        goto cleanup;
    }
    status = scan_mount_weak_device(&scan_case, choices);
    if (status == SCAN_STATUS_OK) {
        status = scan_weak_sector_update(campaign, stream, seed, choices, &scan_case, summary);
    }

cleanup:
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

SCAN_WARN_UNUSED_RESULT enum scan_status scan_run_campaign(const struct scan_target *target,
                                                           const struct scan_config *config,
                                                           FILE *results_stream,
                                                           struct scan_summary *summary_out)
{
    if (target == NULL || config == NULL || results_stream == NULL || summary_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (!target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    size_t weak_choice_capacity = 0U;
    if (scan_weak_choice_capacity(&config->flash_geometry, &weak_choice_capacity) !=
        SCAN_STATUS_OK) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    memset(summary_out, 0, sizeof(*summary_out));
    const struct scan_campaign campaign = {.target = target, .geometry = config->flash_geometry};
    const uint64_t workload_seed = config->workload_seed;
    struct scan_update_trace trace = {NULL, 0U, 0U, false};
    enum scan_status status = scan_measure_update(&campaign, workload_seed, &trace);
    if (status == SCAN_STATUS_OK) {
        summary_out->flash_operations_per_update = trace.count;
    }
    for (uint64_t offset = 1U; offset <= trace.count && status == SCAN_STATUS_OK; ++offset) {
        const struct scan_update_operation operation = trace.operations[offset - 1U];
        for (uint32_t phase = 0U; phase < 2U && status == SCAN_STATUS_OK; ++phase) {
            status = scan_clean_target(&campaign, results_stream, workload_seed, offset, phase,
                                       summary_out);
        }
        if (status == SCAN_STATUS_OK && operation.kind == FSIM_TRACE_OPERATION_PROGRAM) {
            status = scan_torn_program_target(&campaign, results_stream, workload_seed, offset,
                                              summary_out);
        }
        if (status == SCAN_STATUS_OK && operation.kind == FSIM_TRACE_OPERATION_ERASE) {
            const size_t sector =
                (size_t)(operation.address_bytes / (uint64_t)campaign.geometry.sector_size_bytes);
            status = scan_torn_erase_target(&campaign, results_stream, workload_seed, offset,
                                            sector, summary_out);
        }
    }
    free(trace.operations);
    if (status == SCAN_STATUS_OK) {
        status = scan_weak_sector_case(&campaign, results_stream, workload_seed,
                                       weak_choice_capacity, summary_out);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_nested_recovery_case(&campaign, results_stream, workload_seed, summary_out);
    }
    return status;
}
