#ifndef SCAN_SCAN_H
#define SCAN_SCAN_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <flashsim/flashsim.h>

#if defined(__GNUC__) || defined(__clang__)
#define SCAN_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define SCAN_WARN_UNUSED_RESULT
#endif

enum scan_status {
    SCAN_STATUS_OK = 0,
    SCAN_STATUS_INVALID_ARGUMENT = -1,
    SCAN_STATUS_NO_MEMORY = -2,
    SCAN_STATUS_DEVICE_ERROR = -3,
    SCAN_STATUS_IO_ERROR = -4,
    SCAN_STATUS_COUNTER_OVERFLOW = -5,
    /* A resident put of a preloaded campaign was refused or did not land in the sector of its
     * filler put. The plan of the configuration is then not reached. */
    SCAN_STATUS_NOT_PLACED = -6,
    /* A library call of the target ran out of its read budget, so the library did not return. */
    SCAN_STATUS_READ_BUDGET_EXCEEDED = -7
};

struct scan_target;

/* The largest number of filler puts that a preload may make before its update. The plan search
 * measures every count from 0 to this bound. For 16 sectors of 4096 bytes and seed 0x20261018, the
 * plan of every target of the plain preload is reached within it. */
#define SCAN_PRELOAD_MAX_FILLER_PUTS 4096U

/* One campaign's flash and workload. The flash geometry must be one the target supports. */
struct scan_config {
    struct fsim_geometry flash_geometry;
    /* When true, the devices of the campaign have the profile fsim_profile_pre_programming_nor,
     * whose erase starts with a pre-program step. When false, they have the generic NOR profile. */
    bool erase_starts_with_pre_program;
    uint64_t workload_seed;
    /* When true, an interrupted update is put again after recovery, and the campaign writes
     * scan_retry_result records. The weak-sector and nested recovery cases do not run. */
    bool retry_interrupted_update;
    /* When true, filler puts precede the update, as scan_plan_preload finds them, and the campaign
     * writes scan_preload_result records. */
    bool preload_before_update;
    /* When true with preload_before_update, each preloaded case also puts resident keys, which its
     * update never rewrites, so that the sectors the update erases hold live items. The campaign
     * writes scan_resident_preload_result records. Without the preload the switch is refused. */
    bool resident_keys;
    /* When true, a deferred case draws the number of units that its interrupted program completes
     * from its own choice driver, as the first choice of the run. When false, a random driver
     * seeded with the workload seed plus the cut's offset draws it, as in the eager campaign. Only
     * the deferred case reads this switch. */
    bool choose_completed_units;
    /* When true with preload_before_update, the filler count of the preload is the collection plan
     * of scan_plan_collection rather than the erase plan, so that the update erases a sector that
     * holds programmed bytes. Resident keys and the absence of the preload refuse it, as
     * scan_plan_collection does. */
    bool preload_collection;
    /* When true, a completed program of a deferred case settles the unstable bits it reaches, as
     * the device profile does. Only the deferred case reads this switch. */
    bool program_settles_unstable_bits;
    /* The number of deferred bytes that may take a mixed outcome in a deferred case, or 0 for none.
     * Only the deferred case reads this bound. */
    uint32_t max_mixed_bytes;
    /* The number of deviations that the bytes of an interrupted erase may take in a deferred case,
     * or 0 when its erases do not resolve at first access. Only the deferred case reads this bound.
     */
    uint32_t max_erase_deviations;
    /* When true, the reads of a deferred case hold their values until a library instance mounts.
     * Only the deferred case reads this switch. */
    bool hold_reads_until_released;
    /* The first and the last one-based operation of the update that the campaign cuts, both
     * inclusive. Both zero cuts every operation, and the campaign then also runs the weak-sector
     * and the nested recovery cases. Otherwise the range must satisfy 1 <= first <= last <= the
     * update's operation count, and the campaign cuts only its operations and runs neither of those
     * cases, which are not cut points. */
    uint64_t first_cut_operation;
    uint64_t last_cut_operation;
};

/* The filler puts that precede the update of a configuration. `reached` is false when no count up
 * to SCAN_PRELOAD_MAX_FILLER_PUTS makes the update erase a sector, and then `filler_put_count` is
 * zero. Without a preload, the plan is reached with no filler puts. */
struct scan_preload_plan {
    bool reached;
    uint32_t filler_put_count;
};

struct scan_summary {
    uint64_t record_count;
    uint64_t clean_cut_cases;
    uint64_t torn_program_cases;
    uint64_t torn_erase_cases;
    uint64_t weak_sector_cases;
    uint64_t skipped_target_count;
    uint64_t violation_count;
    uint64_t flash_operations_per_update;
    /* Recovery mounts interrupted after an initial update cut. */
    uint64_t nested_recovery_cases;
    /* Set when a preloaded campaign's plan is not reached; the campaign then writes no records. */
    bool preload_not_reached;
};

/* Finds the preload plan of `config` for `target`: the smallest filler count from 0 whose
 * uninterrupted update erases a sector, measured on a freshly formatted store with the workload
 * seed, or the known plan of the target for that seed when the config has no resident keys (see
 * struct scan_target). With `preload_collection`, the plan is the collection plan of
 * scan_plan_collection instead.
 * Without a preload, the plan is reached with no filler puts. Returns INVALID_ARGUMENT for null
 * arguments, for the refusals of scan_plan_collection when `preload_collection` is set, and for a
 * geometry the target does not support when the preload is on; NO_MEMORY or DEVICE_ERROR when a
 * measurement fails, and IO_ERROR when the library rejects a filler put or the update. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_plan_preload(const struct scan_target *target,
                                                           const struct scan_config *config,
                                                           struct scan_preload_plan *plan_out);

/* Finds the collection plan of a plain preload for `target`: the smallest filler count from 0, up
 * to SCAN_PRELOAD_MAX_FILLER_PUTS, whose uninterrupted update makes a collection, an erase of a
 * sector that held a programmed byte before it. The measurement is that of scan_plan_preload. A
 * count that makes no collection within the bound leaves `plan_out->reached` false. Returns
 * INVALID_ARGUMENT for null arguments, for a geometry the target does not support, and for a config
 * without the preload or with resident keys; NO_MEMORY or DEVICE_ERROR when a measurement fails,
 * and IO_ERROR when the library rejects a filler put or the update. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_plan_collection(const struct scan_target *target,
                                                              const struct scan_config *config,
                                                              struct scan_preload_plan *plan_out);

/* Runs a deterministic one-key update workload on the storage library described by `target`,
 * on the flash described by `config`, cutting power at every flash operation, or only at the
 * operations of the cut range of `config`. Writes replayable JSON Lines v1 records to the
 * caller-owned stream. With the preload on and a plan that is not reached, writes no records and
 * sets `preload_not_reached`. Returns INVALID_ARGUMENT for null arguments, for a geometry the
 * target does not support, for a geometry whose choice count overflows, or for a cut range that the
 * update does not hold; NO_MEMORY, DEVICE_ERROR, IO_ERROR when the library rejects an update that
 * no power cut interrupted, or COUNTER_OVERFLOW. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_run_campaign(const struct scan_target *target,
                                                           const struct scan_config *config,
                                                           FILE *results_stream,
                                                           struct scan_summary *summary_out);

/* Runs the uncut run of the campaign of `config` on `target`, checks it with the uninterrupted
 * check, and writes one scan_uncut_result record to `results_stream`. The record carries the family
 * flags of `config`. A campaign whose preload is not reached writes nothing. Counts the record in
 * `summary_out`. Returns INVALID_ARGUMENT for null arguments, NO_MEMORY or DEVICE_ERROR when the
 * run or its check fails, and IO_ERROR when the record cannot be written. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_uncut_target(const struct scan_target *target,
                                                           const struct scan_config *config,
                                                           FILE *results_stream,
                                                           struct scan_summary *summary_out);

#endif
