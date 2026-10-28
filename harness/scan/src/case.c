#include <stdint.h>
#include <string.h>

#include <scan/deferred_case.h>

#include "scan_internal.h"

/* Drops the adapter instance; the flash keeps its contents. */
void scan_destroy_adapter(struct scan_case *scan_case)
{
    if (scan_case->adapter != NULL) {
        scan_case->target->destroy(scan_case->adapter);
        scan_case->adapter = NULL;
    }
}

struct kv_store scan_case_store(const struct scan_case *scan_case)
{
    return scan_case->target->as_store(scan_case->adapter);
}

enum scan_status scan_case_mount(const struct scan_case *scan_case)
{
    return scan_case->target->mount(scan_case->adapter);
}

void scan_case_destroy(struct scan_case *scan_case)
{
    scan_destroy_adapter(scan_case);
    fsim_device_destroy(scan_case->device);
    ref_model_destroy(scan_case->after);
    ref_model_destroy(scan_case->before);
    memset(scan_case, 0, sizeof(*scan_case));
}

/* Reports a completed flash operation of the case's device to the case's watch, with the number of
 * the instance last created. */
static void scan_watch_operation(void *context, uint64_t operation_index,
                                 enum fsim_trace_operation operation, uint64_t address_bytes,
                                 uint64_t length_bytes)
{
    const struct scan_case *scan_case = context;
    scan_case->watch->operation(scan_case->watch->context, scan_case->device, operation_index,
                                operation, address_bytes, length_bytes, scan_case->instance_number);
}

/* Binds a new library instance to the case's device and gives it the next instance number. */
static enum scan_status scan_create_instance(struct scan_case *scan_case)
{
    ++scan_case->instance_number;
    return scan_case->target->create(scan_case->device, &scan_case->adapter);
}

enum scan_status scan_case_mount_empty(const struct scan_campaign *campaign,
                                       struct choice_driver *choices, struct scan_case *scan_case)
{
    scan_case->target = campaign->target;
    scan_case->geometry = campaign->geometry;
    scan_case->retry_interrupted_update = campaign->retry_interrupted_update;
    scan_case->erase_starts_with_pre_program = campaign->erase_starts_with_pre_program;
    const struct fsim_profile *profile = campaign->erase_starts_with_pre_program
                                             ? &fsim_profile_pre_programming_nor
                                             : &fsim_profile_generic_nor;
    const enum fsim_status fsim_status =
        fsim_device_create(&campaign->geometry, profile, &scan_case->device);
    if (fsim_status != FSIM_STATUS_OK) {
        return fsim_status == FSIM_STATUS_NO_MEMORY ? SCAN_STATUS_NO_MEMORY
                                                    : SCAN_STATUS_DEVICE_ERROR;
    }
    if (scan_case->resolve_at_first_read &&
        fsim_device_resolve_at_first_read(scan_case->device, scan_case->max_value_changes) !=
            FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (fsim_device_set_choice_driver(scan_case->device, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (scan_case->watch != NULL &&
        fsim_device_set_operation_observer(scan_case->device, scan_watch_operation, scan_case) !=
            FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (scan_create_instance(scan_case) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (campaign->target->format_and_mount(scan_case->adapter) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

/* Puts the filler key of a preload with the generations 1 to `campaign->filler_put_count`, and
 * adds its last value to the models of `scan_case`. The update leaves the filler key unchanged,
 * so before and after the update it holds that value. Does nothing when the count is zero. */
static enum scan_status scan_put_filler_key(const struct scan_campaign *campaign, uint32_t key_id,
                                            struct scan_case *scan_case)
{
    if (campaign->filler_put_count == 0U) {
        return SCAN_STATUS_OK;
    }
    uint8_t filler_key[WL_KEY_BYTES];
    uint8_t filler_value[WL_VALUE_BYTES];
    if (wl_encode_key(key_id + 2U, filler_key) != WL_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const struct kv_store store = scan_case_store(scan_case);
    for (uint32_t generation = 1U; generation <= campaign->filler_put_count; ++generation) {
        if (wl_encode_value(key_id + 2U, generation, filler_value) != WL_STATUS_OK) {
            return SCAN_STATUS_DEVICE_ERROR;
        }
        if (store.put(store.context, filler_key, sizeof(filler_key), filler_value,
                      sizeof(filler_value)) != KV_STATUS_OK) {
            return SCAN_STATUS_IO_ERROR;
        }
    }
    if (ref_model_put(scan_case->before, filler_key, sizeof(filler_key), filler_value,
                      sizeof(filler_value)) != REF_STATUS_OK ||
        ref_model_put(scan_case->after, filler_key, sizeof(filler_key), filler_value,
                      sizeof(filler_value)) != REF_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

/* Creates a formatted device holding the old value of the one-key update, and records the
 * operation count at which the update starts. The probe key's id follows the workload key's,
 * modulo 2^32. */
enum scan_status scan_case_create(const struct scan_campaign *campaign, uint64_t seed,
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
    const uint32_t probe_key_id = key_id + 1U;
    if (wl_encode_key(key_id, scan_case->key) != WL_STATUS_OK ||
        wl_encode_value(key_id, SCAN_VALUE_OLD_GENERATION, scan_case->old_value) != WL_STATUS_OK ||
        wl_encode_value(key_id, SCAN_VALUE_NEW_GENERATION, scan_case->new_value) != WL_STATUS_OK ||
        wl_encode_key(probe_key_id, scan_case->probe_key) != WL_STATUS_OK ||
        wl_encode_value(probe_key_id, SCAN_PROBE_VALUE_GENERATION, scan_case->probe_value) !=
            WL_STATUS_OK) {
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
    const enum scan_status filler_status = scan_put_filler_key(campaign, key_id, scan_case);
    if (filler_status != SCAN_STATUS_OK) {
        return filler_status;
    }
    struct fsim_stats stats = {0U, 0U};
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    scan_case->base_operation_count = stats.operation_count;
    return SCAN_STATUS_OK;
}

enum scan_status scan_case_update(struct scan_case *scan_case)
{
    const struct kv_store store = scan_case_store(scan_case);
    return store.put(store.context, scan_case->key, sizeof(scan_case->key), scan_case->new_value,
                     sizeof(scan_case->new_value)) == KV_STATUS_OK
               ? SCAN_STATUS_OK
               : SCAN_STATUS_IO_ERROR;
}

enum scan_status scan_create_adapter(struct scan_case *scan_case, struct choice_driver *choices)
{
    if (fsim_device_set_choice_driver(scan_case->device, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return scan_create_instance(scan_case);
}

/* Restarts the library after a power cut: the old instance is dropped, the flash is reopened, and a
 * new instance mounts the image. */
enum scan_status scan_restart_library(struct scan_case *scan_case, struct choice_driver *choices)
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

enum scan_status scan_next_operation_index(const struct scan_case *scan_case, uint64_t *index_out)
{
    struct fsim_stats stats = {0U, 0U};
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *index_out = stats.operation_count + 1U;
    return SCAN_STATUS_OK;
}
