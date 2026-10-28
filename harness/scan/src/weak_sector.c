#include <stdlib.h>

#include "scan_internal.h"

static const struct scan_check_details scan_weak_accepted_details = {
    .violation = "committed update differs from the expected state",
    .oracle_failure = "oracle could not compare weak-sector result",
    .pass = "update committed with weak-sector choices",
};

static const struct scan_check_details scan_weak_rejected_details = {
    .violation = "rejected update left neither complete update state",
    .oracle_failure = "oracle could not compare weak-sector result",
    .pass = "update rejected with weak-sector choices; a complete update state remains",
};

enum scan_status scan_sector_bit_count(const struct fsim_geometry *geometry, size_t *count_out)
{
    if (geometry->sector_size_bytes > SIZE_MAX / SCAN_BITS_PER_BYTE) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const size_t bit_count = geometry->sector_size_bytes * SCAN_BITS_PER_BYTE;
    if (bit_count > SIZE_MAX / sizeof(uint32_t)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *count_out = bit_count;
    return SCAN_STATUS_OK;
}

/* Marks one sector weak with a torn erase whose choices come from `draws`, the draws of that erase.
 * The marking driver is the erase's own, so the record does not hold its choices. */
static enum scan_status scan_mark_sector_weak(struct scan_case *scan_case, size_t sector,
                                              const uint32_t *draws, size_t draw_count)
{
    struct choice_driver *marking = NULL;
    if (choice_create_replay(draws, draw_count, &marking) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    struct fsim_stats stats = {0U, 0U};
    enum scan_status status = SCAN_STATUS_OK;
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK ||
        fsim_device_arm_torn_erase(scan_case->device, stats.operation_count + 1U, sector,
                                   marking) != FSIM_STATUS_OK ||
        fsim_erase_sector(scan_case->device, sector) != FSIM_STATUS_POWER_CUT ||
        fsim_device_reopen(scan_case->device) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    choice_driver_destroy(marking);
    return status;
}

/* Every bit keeps its value, so the library mounts the image it wrote, on sectors that are all
 * weak. The generic profile's erase draws one state per bit. A profile with a pre-program erase
 * draws its phase first, and the pre-program phase keeps each bit's value in the draw that follows
 * the phase, so its draws are the phase and one keep per bit. */
static enum scan_status scan_mark_all_sectors_weak(struct scan_case *scan_case, size_t bit_count)
{
    const bool pre_program = scan_case->erase_starts_with_pre_program;
    const size_t draw_count = pre_program ? bit_count + 1U : bit_count;
    const uint32_t keep_value = pre_program ? SCAN_PRE_PROGRAM_BIT_KEPT : SCAN_ERASE_BIT_UNCHANGED;
    uint32_t *draws = malloc(draw_count * sizeof(*draws));
    if (draws == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    for (size_t index = 0U; index < draw_count; ++index) {
        draws[index] = keep_value;
    }
    if (pre_program) {
        draws[0] = SCAN_ERASE_PHASE_PRE_PROGRAM;
    }
    enum scan_status status = SCAN_STATUS_OK;
    for (size_t sector = 0U; sector < scan_case->geometry.sector_count && status == SCAN_STATUS_OK;
         ++sector) {
        status = scan_mark_sector_weak(scan_case, sector, draws, draw_count);
    }
    free(draws);
    return status;
}

enum scan_status scan_weak_case_prepare(const struct scan_campaign *campaign, uint64_t seed,
                                        struct choice_driver *choices, struct scan_case *scan_case,
                                        bool *mounted_out)
{
    size_t bit_count = 0U;
    if (scan_sector_bit_count(&campaign->geometry, &bit_count) != SCAN_STATUS_OK) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    enum scan_status status = scan_case_create(campaign, seed, NULL, scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    scan_destroy_adapter(scan_case);
    status = scan_mark_all_sectors_weak(scan_case, bit_count);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    *mounted_out = scan_create_adapter(scan_case, choices) == SCAN_STATUS_OK &&
                   scan_case_mount(scan_case) == SCAN_STATUS_OK;
    return SCAN_STATUS_OK;
}

enum scan_status scan_weak_case_check(struct scan_case *scan_case, struct choice_driver *choices,
                                      bool mounted, const char **rule_out, const char **details_out)
{
    if (!mounted) {
        *rule_out = "recovery_mount_failed";
        *details_out = "library did not mount with weak sectors present";
        return SCAN_STATUS_OK;
    }
    const struct kv_store store = scan_case_store(scan_case);
    const bool accepted =
        store.put(store.context, scan_case->key, sizeof(scan_case->key), scan_case->new_value,
                  sizeof(scan_case->new_value)) == KV_STATUS_OK;
    return scan_check_case_state(
        scan_case, choices, accepted ? SCAN_STATE_AFTER : SCAN_STATE_BEFORE_OR_AFTER,
        accepted ? &scan_weak_accepted_details : &scan_weak_rejected_details, rule_out,
        details_out);
}

/* Runs the update of a prepared weak-sector case and writes its record. The record's index is the
 * operation after the mount, where the update starts. */
static enum scan_status scan_weak_sector_record(const struct scan_campaign *campaign, FILE *stream,
                                                uint64_t seed, struct choice_driver *choices,
                                                struct scan_case *scan_case, bool mounted,
                                                struct scan_summary *summary)
{
    uint64_t write_index = 0U;
    if (scan_next_operation_index(scan_case, &write_index) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const char *rule = NULL;
    const char *details = NULL;
    enum scan_status status = scan_weak_case_check(scan_case, choices, mounted, &rule, &details);
    if (status == SCAN_STATUS_OK) {
        status = scan_write_record(campaign, stream, seed, write_index, SCAN_FAULT_WEAK_SECTOR,
                                   choices, rule, details, summary);
    }
    if (status == SCAN_STATUS_OK) {
        ++summary->weak_sector_cases;
    }
    return status;
}

/* The weak programs and unstable reads draw from a random driver seeded with the workload seed. */
enum scan_status scan_weak_sector_case(const struct scan_campaign *campaign, FILE *stream,
                                       uint64_t seed, struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    bool mounted = false;
    if (choice_create_random(seed, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    enum scan_status status = scan_weak_case_prepare(campaign, seed, choices, &scan_case, &mounted);
    if (status == SCAN_STATUS_OK) {
        status =
            scan_weak_sector_record(campaign, stream, seed, choices, &scan_case, mounted, summary);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}
