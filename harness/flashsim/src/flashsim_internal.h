#ifndef FLASHSIM_SRC_FLASHSIM_INTERNAL_H
#define FLASHSIM_SRC_FLASHSIM_INTERNAL_H

#include <stdbool.h>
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

/* Bit loops run over the bits of one byte, from the least significant bit. */
#define FSIM_BITS_PER_BYTE 8U
/* A clean cut chooses one of two phases: 0 before the operation, 1 after it. */
#define FSIM_CUT_PHASE_COUNT 2U
/* Each read of an unstable bit chooses the value it reads as: 0 or 1. */
#define FSIM_UNSTABLE_READ_VALUE_COUNT 2U
/* The state that each eligible 1 to 0 transition of an interrupted or weak program chooses. */
#define FSIM_PROGRAM_BIT_UNCHANGED   0U
#define FSIM_PROGRAM_BIT_PROGRAMMED  1U
#define FSIM_PROGRAM_BIT_UNSTABLE    2U
#define FSIM_PROGRAM_BIT_STATE_COUNT 3U
/* The state that each bit of a torn erase chooses. */
#define FSIM_ERASE_BIT_ERASED      0U
#define FSIM_ERASE_BIT_UNCHANGED   1U
#define FSIM_ERASE_BIT_UNSTABLE    2U
#define FSIM_ERASE_BIT_STATE_COUNT 3U
/* The value of a weak sector's flag; a sector that is not weak has the flag 0. */
#define FSIM_WEAK_SECTOR_FLAG 1U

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
    bool clean_cut_armed;
    bool interrupted;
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
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_prepare_operation(const struct fsim_device *device,
                                                                uint64_t nanoseconds_per_unit,
                                                                size_t unit_count,
                                                                uint64_t *next_time_ns_out);

/* Commits one completed operation to the counters and clock. */
void fsim_complete_operation(struct fsim_device *device, uint64_t next_time_ns);

/* Reports a completed operation to the attached observer; the device counters already include it.
 */
void fsim_notify_operation(const struct fsim_device *device, enum fsim_trace_operation operation,
                           uint64_t address_bytes, uint64_t length_bytes);

/* Returns true when the armed torn fault applies to the operation about to run. */
bool fsim_torn_operation_is_due(const struct fsim_device *device);

/* Returns a choice value in [0, upper_bound) and maps choice failures to simulator statuses:
 * NO_MEMORY, COUNTER_OVERFLOW, or CHOICE_ERROR for any other failure. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_pick_value(struct choice_driver *choices,
                                                         uint32_t upper_bound, uint32_t *value_out);

/* Returns true when the armed clean cut targets the operation about to run. */
bool fsim_clean_cut_is_due(const struct fsim_device *device);

/* Completes an operation and reports a power cut when the cut falls after it. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_finish_operation(struct fsim_device *device, uint64_t next_time_ns, bool clean_cut_is_due);

/* Completes an interrupted torn operation, leaving the device interrupted and the fault cleared. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_finish_torn_operation(struct fsim_device *device,
                                                                    uint64_t next_time_ns);

/* Returns true when `profile` is the generic NOR profile supported by torn faults and images. */
bool fsim_profile_is_generic_nor(const struct fsim_profile *profile);

/* Forgets an armed torn fault and its choice driver. */
void fsim_clear_torn_fault(struct fsim_device *device);

#endif
