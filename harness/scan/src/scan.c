#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <littlefs_kv/littlefs_kv.h>
#include <oracle/oracle.h>
#include <refmodel/refmodel.h>
#include <scan/record.h>
#include <scan/scan.h>
#include <workload/workload.h>

enum {
    SCAN_BLOCK_SIZE_BYTES = 256,
    SCAN_BLOCK_COUNT = 8,
    SCAN_READ_SIZE_BYTES = 16,
    SCAN_PROGRAM_SIZE_BYTES = 16,
    SCAN_VALUE_OLD_GENERATION = 1,
    SCAN_VALUE_NEW_GENERATION = 2,
    SCAN_KEY_CAPACITY = 1
};

struct scan_case {
    struct fsim_device *device;
    struct lfs_kv *adapter;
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

static void scan_case_destroy(struct scan_case *scan_case)
{
    lfs_kv_destroy(scan_case->adapter);
    fsim_device_destroy(scan_case->device);
    ref_model_destroy(scan_case->after);
    ref_model_destroy(scan_case->before);
    memset(scan_case, 0, sizeof(*scan_case));
}

static enum scan_status scan_case_mount_empty(struct choice_driver *choices,
                                              struct scan_case *scan_case)
{
    const struct fsim_geometry flash_geometry = {.sector_size_bytes = SCAN_BLOCK_SIZE_BYTES,
                                                 .sector_count = SCAN_BLOCK_COUNT,
                                                 .read_unit_bytes = SCAN_READ_SIZE_BYTES,
                                                 .program_unit_bytes = SCAN_PROGRAM_SIZE_BYTES};
    const struct lfs_kv_geometry filesystem_geometry = {.block_size_bytes = SCAN_BLOCK_SIZE_BYTES,
                                                        .block_count = SCAN_BLOCK_COUNT,
                                                        .read_size_bytes = SCAN_READ_SIZE_BYTES,
                                                        .program_size_bytes =
                                                            SCAN_PROGRAM_SIZE_BYTES};
    const enum fsim_status fsim_status =
        fsim_device_create(&flash_geometry, &fsim_profile_generic_nor, &scan_case->device);
    if (fsim_status != FSIM_STATUS_OK) {
        return fsim_status == FSIM_STATUS_NO_MEMORY ? SCAN_STATUS_NO_MEMORY
                                                    : SCAN_STATUS_DEVICE_ERROR;
    }
    if (lfs_kv_create(scan_case->device, &filesystem_geometry, &scan_case->adapter) !=
        LFS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (choices != NULL &&
        lfs_kv_set_choice_driver(scan_case->adapter, choices) != LFS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (lfs_kv_format_and_mount(scan_case->adapter) != LFS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_case_create(uint64_t seed, struct choice_driver *choices,
                                         struct scan_case *scan_case)
{
    enum scan_status status = scan_case_mount_empty(choices, scan_case);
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
    const struct kv_store store = lfs_kv_as_store(scan_case->adapter);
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
    const struct kv_store store = lfs_kv_as_store(scan_case->adapter);
    return store.put(store.context, scan_case->key, sizeof(scan_case->key), scan_case->new_value,
                     sizeof(scan_case->new_value)) == KV_STATUS_OK
               ? SCAN_STATUS_OK
               : SCAN_STATUS_IO_ERROR;
}

static enum scan_status scan_measure_update(uint64_t seed, uint64_t *operation_count_out)
{
    struct scan_case scan_case = {0};
    enum scan_status status = scan_case_create(seed, NULL, &scan_case);
    if (status != SCAN_STATUS_OK) {
        scan_case_destroy(&scan_case);
        return status;
    }
    status = scan_case_update(&scan_case);
    struct fsim_stats stats = {0U, 0U};
    if (status == SCAN_STATUS_OK &&
        fsim_device_get_stats(scan_case.device, &stats) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK && stats.operation_count <= scan_case.base_operation_count) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        *operation_count_out = stats.operation_count - scan_case.base_operation_count;
    }
    scan_case_destroy(&scan_case);
    return status;
}

static enum scan_status scan_write_record(FILE *stream, uint64_t seed, uint64_t cut_index,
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
    const struct scan_record record = {.library = "littlefs",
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

static enum scan_status scan_check_uninterrupted(struct scan_case *scan_case,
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
    const struct kv_store store = lfs_kv_as_store(scan_case->adapter);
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

static enum scan_status scan_check_interrupted(struct scan_case *scan_case, const char **rule_out,
                                               const char **details_out)
{
    const struct kv_store store = lfs_kv_as_store(scan_case->adapter);
    if (store.reopen(store.context) != KV_STATUS_OK) {
        *rule_out = "recovery_mount_failed";
        *details_out = "LittleFS did not mount after interruption";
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

static enum scan_status scan_recover_and_check(struct scan_case *scan_case,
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

static enum scan_status scan_run_fault_target(FILE *stream, uint64_t seed,
                                              uint64_t target_operation_index,
                                              enum scan_fault_model fault_model,
                                              const struct choice_driver *choices,
                                              struct scan_case *scan_case,
                                              struct scan_summary *summary, bool record_untriggered)
{
    (void)scan_case_update(scan_case);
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
    status = scan_write_record(stream, seed, target_operation_index, fault_model, choices, rule,
                               details, summary);
    if (status == SCAN_STATUS_OK) {
        scan_count_case(summary, fault_model);
        if (!triggered) {
            ++summary->skipped_target_count;
        }
    }
    return status;
}

static enum scan_status scan_clean_target(FILE *stream, uint64_t seed, uint64_t offset,
                                          uint32_t phase, struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    const uint32_t phase_value = phase;
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_create_replay(&phase_value, 1U, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_case_create(seed, choices, &scan_case);
    const uint64_t target = scan_case.base_operation_count + offset;
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_clean_cut(scan_case.device, target, choices) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_run_fault_target(stream, seed, target, SCAN_FAULT_CLEAN_CUT, choices,
                                       &scan_case, summary, true);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

static enum scan_status scan_torn_program_target(FILE *stream, uint64_t seed, uint64_t offset,
                                                 struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_create_random(seed + offset, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_case_create(seed, choices, &scan_case);
    const uint64_t target_index = scan_case.base_operation_count + offset;
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_torn_program(scan_case.device, target_index, choices) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_run_fault_target(stream, seed, target_index, SCAN_FAULT_TORN_PROGRAM, choices,
                                       &scan_case, summary, true);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

static enum scan_status scan_torn_erase_target(FILE *stream, uint64_t seed, uint64_t offset,
                                               size_t sector, struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_create_random(seed + offset + sector, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_case_create(seed, choices, &scan_case);
    const uint64_t target = scan_case.base_operation_count + offset;
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_torn_erase(scan_case.device, target, sector, choices) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_run_fault_target(stream, seed, target, SCAN_FAULT_TORN_ERASE, choices,
                                       &scan_case, summary, false);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

static enum scan_status scan_mark_all_sectors_weak(struct scan_case *scan_case,
                                                   struct choice_driver *choices)
{
    for (size_t sector = 0U; sector < SCAN_BLOCK_COUNT; ++sector) {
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
    const struct lfs_kv_geometry geometry = {.block_size_bytes = SCAN_BLOCK_SIZE_BYTES,
                                             .block_count = SCAN_BLOCK_COUNT,
                                             .read_size_bytes = SCAN_READ_SIZE_BYTES,
                                             .program_size_bytes = SCAN_PROGRAM_SIZE_BYTES};
    if (lfs_kv_create(scan_case->device, &geometry, &scan_case->adapter) != LFS_KV_STATUS_OK ||
        lfs_kv_set_choice_driver(scan_case->adapter, choices) != LFS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_mount_weak_device(struct scan_case *scan_case,
                                               struct choice_driver *choices)
{
    const enum scan_status status = scan_create_adapter(scan_case, choices);
    if (status != SCAN_STATUS_OK || lfs_kv_mount(scan_case->adapter) != LFS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_prepare_nested_case(uint64_t seed, struct choice_driver *choices,
                                                 struct scan_case *scan_case)
{
    enum scan_status status = scan_case_create(seed, NULL, scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    const uint64_t target = scan_case->base_operation_count + 1U;
    if (fsim_device_arm_clean_cut(scan_case->device, target, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    (void)scan_case_update(scan_case);
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK ||
        !interrupted) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    lfs_kv_destroy(scan_case->adapter);
    scan_case->adapter = NULL;
    return fsim_device_reopen(scan_case->device) == FSIM_STATUS_OK ? SCAN_STATUS_OK
                                                                   : SCAN_STATUS_DEVICE_ERROR;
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
    const enum lfs_kv_status first_mount_status = lfs_kv_mount(scan_case->adapter);
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (first_mount_status == LFS_KV_STATUS_OK || !interrupted) {
        *rule_out = "recovery_cut_not_observed";
        *details_out = "the scheduled recovery cut did not interrupt the first mount";
        return SCAN_STATUS_OK;
    }
    if (fsim_device_reopen(scan_case->device) != FSIM_STATUS_OK ||
        lfs_kv_mount(scan_case->adapter) != LFS_KV_STATUS_OK) {
        *rule_out = "recovery_retry_mount_failed";
        *details_out = "LittleFS did not mount after the recovery interruption was cleared";
        return SCAN_STATUS_OK;
    }
    const struct kv_store store = lfs_kv_as_store(scan_case->adapter);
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

static enum scan_status scan_nested_recovery_case(FILE *stream, uint64_t seed,
                                                  struct scan_summary *summary)
{
    const uint32_t choices_sequence[2] = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    if (choice_create_replay(choices_sequence, 2U, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    enum scan_status status = scan_prepare_nested_case(seed, choices, &scan_case);
    uint64_t target = 0U;
    const char *rule = NULL;
    const char *details = NULL;
    if (status == SCAN_STATUS_OK) {
        status = scan_check_nested_mount(&scan_case, choices, &target, &rule, &details);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_write_record(stream, seed, target, SCAN_FAULT_CLEAN_CUT, choices, rule,
                                   details, summary);
    }
    if (status == SCAN_STATUS_OK) {
        ++summary->nested_recovery_cases;
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

static enum scan_status scan_weak_sector_update(FILE *stream, uint64_t seed,
                                                const struct choice_driver *choices,
                                                struct scan_case *scan_case,
                                                struct scan_summary *summary)
{
    struct fsim_stats stats = {0U, 0U};
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const uint64_t write_index = stats.operation_count + 1U;
    const struct kv_store store = lfs_kv_as_store(scan_case->adapter);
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
    const enum scan_status status = scan_write_record(
        stream, seed, write_index, SCAN_FAULT_WEAK_SECTOR, choices, rule, details, summary);
    if (status == SCAN_STATUS_OK) {
        ++summary->weak_sector_cases;
    }
    return status;
}

static enum scan_status scan_weak_sector_case(FILE *stream, uint64_t seed,
                                              struct scan_summary *summary)
{
    const size_t erase_choice_count = (size_t)SCAN_BLOCK_SIZE_BYTES * 8U * SCAN_BLOCK_COUNT;
    const size_t write_choice_capacity = 65536U;
    const size_t choice_capacity = erase_choice_count + write_choice_capacity;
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
    status = scan_case_create(seed, NULL, &scan_case);
    if (status != SCAN_STATUS_OK) {
        goto cleanup;
    }
    lfs_kv_destroy(scan_case.adapter);
    scan_case.adapter = NULL;
    status = scan_mark_all_sectors_weak(&scan_case, choices);
    if (status != SCAN_STATUS_OK) {
        goto cleanup;
    }
    status = scan_mount_weak_device(&scan_case, choices);
    if (status == SCAN_STATUS_OK) {
        status = scan_weak_sector_update(stream, seed, choices, &scan_case, summary);
    }

cleanup:
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_littlefs_campaign(FILE *results_stream, uint64_t workload_seed,
                           struct scan_summary *summary_out)
{
    if (results_stream == NULL || summary_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    memset(summary_out, 0, sizeof(*summary_out));
    uint64_t update_operation_count = 0U;
    enum scan_status status = scan_measure_update(workload_seed, &update_operation_count);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    summary_out->flash_operations_per_update = update_operation_count;
    for (uint64_t offset = 1U; offset <= update_operation_count && status == SCAN_STATUS_OK;
         ++offset) {
        for (uint32_t phase = 0U; phase < 2U && status == SCAN_STATUS_OK; ++phase) {
            status = scan_clean_target(results_stream, workload_seed, offset, phase, summary_out);
        }
        if (status == SCAN_STATUS_OK) {
            status = scan_torn_program_target(results_stream, workload_seed, offset, summary_out);
        }
        for (size_t sector = 0U; sector < SCAN_BLOCK_COUNT && status == SCAN_STATUS_OK; ++sector) {
            status =
                scan_torn_erase_target(results_stream, workload_seed, offset, sector, summary_out);
        }
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_weak_sector_case(results_stream, workload_seed, summary_out);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_nested_recovery_case(results_stream, workload_seed, summary_out);
    }
    return status;
}
