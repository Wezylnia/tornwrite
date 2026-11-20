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
    scan_residency_destroy(&scan_case->residency);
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
    if (fsim_device_release_held_reads(scan_case->device) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return scan_case->target->create(scan_case->device, &scan_case->adapter);
}

/* Returns the flash profile of the campaign's devices: the pre-program NOR profile when the erase
 * starts with a pre-program step, and the generic NOR profile otherwise. */
const struct fsim_profile *scan_campaign_profile(const struct scan_campaign *campaign)
{
    return campaign->erase_starts_with_pre_program ? &fsim_profile_pre_programming_nor
                                                   : &fsim_profile_generic_nor;
}

/* Sets the resolution of the device of `scan_case`: resolution at first access with its bound, then
 * the mixed bytes, the erase deviations and the held reads, each only when its bound or switch is
 * set. */
static enum scan_status scan_apply_resolution(struct scan_case *scan_case)
{
    if (scan_case->resolve_at_first_access &&
        fsim_device_resolve_at_first_access(scan_case->device, scan_case->max_value_changes) !=
            FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (scan_case->max_mixed_bytes != 0U &&
        fsim_device_set_max_mixed_bytes(scan_case->device, scan_case->max_mixed_bytes) !=
            FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if ((scan_case->max_erase_deviations != 0U || scan_case->resolve_erases_at_first_access) &&
        fsim_device_resolve_erases_at_first_access(
            scan_case->device, scan_case->max_erase_deviations) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (scan_case->hold_reads_until_released &&
        fsim_device_hold_reads_until_released(scan_case->device) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

enum scan_status scan_case_mount_empty(const struct scan_campaign *campaign,
                                       struct choice_driver *choices, struct scan_case *scan_case)
{
    scan_case->target = campaign->target;
    scan_case->geometry = campaign->geometry;
    scan_case->retry_interrupted_update = campaign->retry_interrupted_update;
    scan_case->erase_starts_with_pre_program = campaign->erase_starts_with_pre_program;
    scan_case->residency = (struct scan_residency){NULL, 0U};
    if (campaign->resident_keys && scan_residency_create(campaign->geometry.sector_count,
                                                         &scan_case->residency) != SCAN_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    struct fsim_profile profile = *scan_campaign_profile(campaign);
    profile.program_settles_unstable_bits = scan_case->program_settles_unstable_bits;
    const enum fsim_status fsim_status =
        fsim_device_create(&campaign->geometry, &profile, &scan_case->device);
    if (fsim_status != FSIM_STATUS_OK) {
        return fsim_status == FSIM_STATUS_NO_MEMORY ? SCAN_STATUS_NO_MEMORY
                                                    : SCAN_STATUS_DEVICE_ERROR;
    }
    if (scan_apply_resolution(scan_case) != SCAN_STATUS_OK) {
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

/* Tracks the operations of one put of a preloaded case: the sector of its first program, and the
 * residency marks of the sectors that it erases. Each operation is forwarded to the observer that
 * the device held before the put, so a watch or a trace keeps observing the case. */
struct scan_placement_tracker {
    struct scan_case *scan_case;
    fsim_operation_observer previous_observer;
    void *previous_context;
    bool program_seen;
    size_t program_sector;
};

static void scan_track_placement(void *context, uint64_t operation_index,
                                 enum fsim_trace_operation operation, uint64_t address_bytes,
                                 uint64_t length_bytes)
{
    struct scan_placement_tracker *tracker = context;
    struct scan_case *scan_case = tracker->scan_case;
    if (tracker->previous_observer != NULL) {
        tracker->previous_observer(tracker->previous_context, operation_index, operation,
                                   address_bytes, length_bytes);
    }
    const size_t sector = (size_t)(address_bytes / (uint64_t)scan_case->geometry.sector_size_bytes);
    if (operation == FSIM_TRACE_OPERATION_ERASE) {
        scan_residency_clear(&scan_case->residency, sector);
    } else if (operation == FSIM_TRACE_OPERATION_PROGRAM && !tracker->program_seen) {
        tracker->program_seen = true;
        tracker->program_sector = sector;
    }
}

/* Attaches the placement tracker to the device of the case, in place of the observer that the
 * device holds. The tracker keeps that observer and forwards each operation to it. */
static enum scan_status scan_begin_placement(struct scan_case *scan_case,
                                             struct scan_placement_tracker *tracker)
{
    tracker->scan_case = scan_case;
    tracker->program_seen = false;
    tracker->program_sector = 0U;
    if (fsim_device_get_operation_observer(scan_case->device, &tracker->previous_observer,
                                           &tracker->previous_context) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return fsim_device_set_operation_observer(scan_case->device, scan_track_placement, tracker) ==
                   FSIM_STATUS_OK
               ? SCAN_STATUS_OK
               : SCAN_STATUS_DEVICE_ERROR;
}

/* Gives the device of the case back the observer that it held before the placement. */
static enum scan_status scan_end_placement(struct scan_case *scan_case,
                                           const struct scan_placement_tracker *tracker)
{
    return fsim_device_set_operation_observer(scan_case->device, tracker->previous_observer,
                                              tracker->previous_context) == FSIM_STATUS_OK
               ? SCAN_STATUS_OK
               : SCAN_STATUS_DEVICE_ERROR;
}

/* Returns the key id of the resident with `resident_index`. The residents follow the workload
 * key, the probe key and the filler key. */
static uint32_t scan_resident_key_id(uint32_t key_id, uint32_t resident_index)
{
    return key_id + 3U + resident_index;
}

/* Puts one resident key into `sector`, where a filler put has just started to program, and marks
 * the sector. Returns NOT_PLACED when the store refuses the put, or when its first program does not
 * lie in `sector`. */
static enum scan_status scan_put_resident(uint32_t key_id, size_t sector,
                                          struct scan_case *scan_case)
{
    const uint32_t resident_id = scan_resident_key_id(key_id, scan_case->resident_count);
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    if (wl_encode_key(resident_id, key) != WL_STATUS_OK ||
        wl_encode_value(resident_id, SCAN_RESIDENT_VALUE_GENERATION, value) != WL_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    struct scan_placement_tracker tracker = {scan_case, NULL, NULL, false, 0U};
    if (scan_begin_placement(scan_case, &tracker) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const struct kv_store store = scan_case_store(scan_case);
    const bool stored =
        store.put(store.context, key, sizeof(key), value, sizeof(value)) == KV_STATUS_OK;
    if (scan_end_placement(scan_case, &tracker) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (!stored || !tracker.program_seen || tracker.program_sector != sector) {
        return SCAN_STATUS_NOT_PLACED;
    }
    if (scan_residency_mark(&scan_case->residency, sector) != SCAN_STATUS_OK ||
        ref_model_put(scan_case->before, key, sizeof(key), value, sizeof(value)) != REF_STATUS_OK ||
        ref_model_put(scan_case->after, key, sizeof(key), value, sizeof(value)) != REF_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    ++scan_case->resident_count;
    return SCAN_STATUS_OK;
}

/* Puts one generation of the filler key. With resident keys, the put is tracked: when its first
 * program starts a sector that holds no resident, a resident is put into that sector. */
static enum scan_status scan_put_filler_generation(bool resident_keys, uint32_t key_id,
                                                   const uint8_t *filler_key, uint32_t generation,
                                                   struct scan_case *scan_case)
{
    uint8_t filler_value[WL_VALUE_BYTES];
    if (wl_encode_value(key_id + 2U, generation, filler_value) != WL_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    struct scan_placement_tracker tracker = {scan_case, NULL, NULL, false, 0U};
    if (resident_keys && scan_begin_placement(scan_case, &tracker) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const struct kv_store store = scan_case_store(scan_case);
    const bool stored = store.put(store.context, filler_key, WL_KEY_BYTES, filler_value,
                                  sizeof(filler_value)) == KV_STATUS_OK;
    if (resident_keys && scan_end_placement(scan_case, &tracker) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (!stored) {
        return SCAN_STATUS_IO_ERROR;
    }
    if (resident_keys && tracker.program_seen &&
        scan_residency_needs_resident(&scan_case->residency, tracker.program_sector)) {
        return scan_put_resident(key_id, tracker.program_sector, scan_case);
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
    for (uint32_t generation = 1U; generation <= campaign->filler_put_count; ++generation) {
        const enum scan_status status = scan_put_filler_generation(
            campaign->resident_keys, key_id, filler_key, generation, scan_case);
        if (status != SCAN_STATUS_OK) {
            return status;
        }
    }
    if (wl_encode_value(key_id + 2U, campaign->filler_put_count, filler_value) != WL_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (ref_model_put(scan_case->before, filler_key, sizeof(filler_key), filler_value,
                      sizeof(filler_value)) != REF_STATUS_OK ||
        ref_model_put(scan_case->after, filler_key, sizeof(filler_key), filler_value,
                      sizeof(filler_value)) != REF_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

/* The keys that the models of a case hold: the workload key and the filler key, and with resident
 * keys at most one resident per filler put. */
static size_t scan_model_key_capacity(const struct scan_campaign *campaign)
{
    return SCAN_KEY_CAPACITY + (campaign->resident_keys ? campaign->filler_put_count : 0U);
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
    if (ref_model_create(scan_model_key_capacity(campaign), WL_KEY_BYTES, WL_VALUE_BYTES,
                         &scan_case->before) != REF_STATUS_OK ||
        ref_model_create(scan_model_key_capacity(campaign), WL_KEY_BYTES, WL_VALUE_BYTES,
                         &scan_case->after) != REF_STATUS_OK) {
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

const char *scan_read_budget_details(struct scan_case *scan_case)
{
    struct scan_read_budget_stall stall = {0U, 0U, 0U};
    if (scan_case->target->read_budget_stall == NULL ||
        !scan_case->target->read_budget_stall(scan_case->adapter, &stall)) {
        return "library read budget ran out";
    }
    (void)snprintf(scan_case->read_budget_details, sizeof(scan_case->read_budget_details),
                   "library read budget of %llu reads ran out at read %llu, which was %llu bytes "
                   "at address %llu",
                   (unsigned long long)stall.budget_reads,
                   (unsigned long long)stall.budget_reads + 1ULL,
                   (unsigned long long)stall.length_bytes, (unsigned long long)stall.address_bytes);
    return scan_case->read_budget_details;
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
