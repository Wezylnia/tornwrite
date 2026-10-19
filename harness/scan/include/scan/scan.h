#ifndef SCAN_SCAN_H
#define SCAN_SCAN_H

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
    SCAN_STATUS_COUNTER_OVERFLOW = -5
};

struct scan_target;

/* One campaign's flash and workload. The flash geometry must be one the target supports. */
struct scan_config {
    struct fsim_geometry flash_geometry;
    uint64_t workload_seed;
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
};

/* Runs a deterministic one-key update workload on the storage library described by `target`,
 * on the flash described by `config`, cutting power at every flash operation. Writes replayable
 * JSON Lines v1 records to the caller-owned stream. Returns INVALID_ARGUMENT for null arguments,
 * for a geometry the target does not support, or for a geometry whose choice count overflows;
 * NO_MEMORY, DEVICE_ERROR, IO_ERROR when the library rejects an update that no power cut
 * interrupted, or COUNTER_OVERFLOW. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_run_campaign(const struct scan_target *target,
                                                           const struct scan_config *config,
                                                           FILE *results_stream,
                                                           struct scan_summary *summary_out);

#endif
