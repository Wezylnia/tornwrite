#ifndef FLASHSIM_SRC_FLASHSIM_INTERNAL_H
#define FLASHSIM_SRC_FLASHSIM_INTERNAL_H

#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>

enum fsim_cut_phase {
    FSIM_CUT_PHASE_INVALID = -1,
    FSIM_CUT_PHASE_BEFORE = 0,
    FSIM_CUT_PHASE_AFTER = 1
};

enum fsim_torn_kind { FSIM_TORN_NONE = 0, FSIM_TORN_PROGRAM = 1, FSIM_TORN_ERASE = 2 };

struct fsim_device {
    struct fsim_geometry geometry;
    struct fsim_profile profile;
    size_t size_bytes;
    uint8_t *storage;
    uint8_t *unstable_masks;
    uint64_t *erase_counts;
    uint8_t *weak_sectors;
    struct fsim_timing timing;
    struct fsim_stats stats;
    uint64_t clean_cut_operation_index;
    enum fsim_cut_phase clean_cut_phase;
    int clean_cut_armed;
    int interrupted;
    enum fsim_torn_kind torn_kind;
    uint64_t torn_operation_index;
    size_t torn_sector_index;
    struct choice_driver *torn_choices;
    /* Driver attached by fsim_device_set_choice_driver; NULL when none is attached. */
    struct choice_driver *choices;
    /* Observer attached by fsim_device_set_operation_observer; NULL when none is attached. */
    fsim_operation_observer operation_observer;
    void *operation_observer_context;
};

/* Advances the simulated clock for one operation and reports when it would overflow. */
enum fsim_status fsim_prepare_operation(const struct fsim_device *device,
                                        uint64_t nanoseconds_per_unit, size_t unit_count,
                                        uint64_t *next_time_ns_out);

/* Commits one completed operation to the counters and clock. */
void fsim_complete_operation(struct fsim_device *device, uint64_t next_time_ns);

/* Reports a completed operation to the attached observer; the device counters already include it.
 */
void fsim_notify_operation(const struct fsim_device *device, enum fsim_trace_operation operation,
                           uint64_t address_bytes, uint64_t length_bytes);

/* Returns nonzero when the armed torn fault applies to the operation about to run. */
int fsim_torn_operation_is_due(const struct fsim_device *device);

/* Returns a choice value in [0, upper_bound) and maps choice failures to simulator statuses. */
enum fsim_status fsim_pick_value(struct choice_driver *choices, uint32_t upper_bound,
                                 uint32_t *value_out);

/* Returns nonzero when the armed clean cut targets the operation about to run. */
int fsim_clean_cut_is_due(const struct fsim_device *device);

/* Completes an operation and reports a power cut when the cut falls after it. */
enum fsim_status fsim_finish_operation(struct fsim_device *device, uint64_t next_time_ns,
                                       int clean_cut_is_due);

/* Completes an interrupted torn operation, leaving the device interrupted and the fault cleared. */
enum fsim_status fsim_finish_torn_operation(struct fsim_device *device, uint64_t next_time_ns);

/* Returns nonzero when `profile` is the generic NOR profile supported by torn faults and images. */
int fsim_profile_is_generic_nor(const struct fsim_profile *profile);

/* Forgets an armed torn fault and its choice driver. */
void fsim_clear_torn_fault(struct fsim_device *device);

#endif
