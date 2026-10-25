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
/* The last value that a read of a byte drew: none yet, zero, or one. A zeroed array holds none. */
#define FSIM_LAST_READ_NONE 0U
#define FSIM_LAST_READ_ZERO 1U
#define FSIM_LAST_READ_ONE  2U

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
    /* Resolution at first read; see fsim_device_resolve_at_first_read. */
    bool resolve_at_first_read;
    uint32_t max_value_changes;
    uint32_t value_change_count;
    /* Deferred bits of each byte, pending until the byte is first accessed. */
    uint8_t *deferred_masks;
    /* The last value that a read of each byte drew, encoded with the FSIM_LAST_READ values. */
    uint8_t *last_read_values;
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

/* Copy of the stored, unstable, deferred and last-read state of a byte range, kept while a
 * request may still fail. */
struct fsim_snapshot {
    size_t address_bytes;
    size_t length_bytes;
    uint32_t value_change_count;
    uint8_t *stored_bytes;
    uint8_t *unstable_masks;
    uint8_t *deferred_masks;
    uint8_t *last_read_values;
};

/* Returns true when the sector that holds `address_bytes` is weak. */
bool fsim_address_in_weak_sector(const struct fsim_device *device, size_t address_bytes);

/* Copies the state of a byte range into `snapshot_out`. Returns NO_MEMORY and keeps no copy when
 * an allocation fails. Release a copy with fsim_snapshot_free. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_snapshot_take(const struct fsim_device *device,
                                                            size_t address_bytes,
                                                            size_t length_bytes,
                                                            struct fsim_snapshot *snapshot_out);

/* Writes a snapshot back to its byte range and to the value-change count. */
void fsim_snapshot_restore(struct fsim_device *device, const struct fsim_snapshot *snapshot);

/* Releases the copies of a snapshot. Accepts copies that are NULL. */
void fsim_snapshot_free(struct fsim_snapshot *snapshot);

/* One flash_operation record read from a trace line. */
struct fsim_trace_record {
    uint64_t operation_index;
    enum fsim_trace_operation operation;
    uint64_t address_bytes;
    uint64_t length_bytes;
    int32_t result;
};

/* Parses the `length` bytes of `line`, without a line end, as one flash_operation record of schema
 * version 1: the fields of docs/record-schema.md in their order, with optional white space between
 * tokens, strings without escapes and unsigned numbers without a sign or a leading zero. The result
 * is zero or negative and fits in 32 bits, and the operation index and the length are not zero.
 * Returns INVALID_TRACE for any other text and leaves `record_out` unchanged. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_trace_parse_record(const char *line, size_t length, struct fsim_trace_record *record_out);

/* Resolves the deferred bits of each byte in the range, one state draw per deferred byte, in
 * increasing address order. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_resolve_deferred_range(struct fsim_device *device,
                                                                     size_t address_bytes,
                                                                     size_t length_bytes,
                                                                     struct choice_driver *choices);

/* Marks the eligible bits of the interrupted unit as deferred, for each byte outside a weak
 * sector. The unit starts `unit_offset_bytes` after `address_bytes`. */
void fsim_defer_interrupted_unit(struct fsim_device *device, size_t address_bytes,
                                 size_t unit_offset_bytes, size_t unit_size_bytes,
                                 const uint8_t *desired_bytes);

/* Reads a byte range in resolution mode. The buffer changes only when every draw succeeds. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_materialize_resolving_read(struct fsim_device *device, size_t address_bytes, uint8_t *buffer,
                                size_t length_bytes, struct choice_driver *choices);

/* Clears the deferred bits and the last read values of a byte range. */
void fsim_clear_resolution_range(struct fsim_device *device, size_t address_bytes,
                                 size_t length_bytes);

#endif
