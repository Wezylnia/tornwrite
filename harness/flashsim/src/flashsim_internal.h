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

/* How a program or an erase takes effect: as requested, as the armed torn fault interrupts it, or
 * as the end of life of a worn sector makes it fail. */
enum fsim_access_mode { FSIM_ACCESS_NORMAL = 0, FSIM_ACCESS_TORN = 1, FSIM_ACCESS_FAILED = 2 };

/* The generic NOR profile erases every byte to all ones. */
#define FSIM_GENERIC_NOR_ERASED_VALUE 0xFFU
/* The end-of-life choice of a worn sector draws one of two outcomes: 0 completes the access and 1
 * fails it. */
#define FSIM_END_OF_LIFE_OUTCOME_COUNT 2U
#define FSIM_END_OF_LIFE_FAILED        1U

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
/* The state draw of a deferred byte in resolution at first access has a fourth state, mixed, while
 * the device can still take a mixed byte. A byte needs at least two deferred bits to be mixed, and
 * a mixed byte draws one of the 2^n - 2 subsets of its n deferred bits: not none, not all. */
#define FSIM_PROGRAM_BIT_MIXED                  3U
#define FSIM_PROGRAM_BIT_STATE_COUNT_WITH_MIXED 4U
#define FSIM_MIXED_MIN_DEFERRED_BITS            2U
#define FSIM_MIXED_EXCLUDED_SUBSETS             2U
/* The state that each bit of a torn erase chooses. */
#define FSIM_ERASE_BIT_ERASED      0U
#define FSIM_ERASE_BIT_UNCHANGED   1U
#define FSIM_ERASE_BIT_UNSTABLE    2U
#define FSIM_ERASE_BIT_STATE_COUNT 3U
/* The base that an interrupted erase draws in resolution of erases: 0 erased, 1 unchanged. */
#define FSIM_ERASE_BASE_STATE_COUNT 2U
#define FSIM_ERASE_BASE_DRAW_ERASED 0U
/* The outcome that the first access of a deferred byte of an interrupted erase draws: 0 the base, 1
 * the other result, 2 unstable. */
#define FSIM_ERASE_OUTCOME_BASE     0U
#define FSIM_ERASE_OUTCOME_OTHER    1U
#define FSIM_ERASE_OUTCOME_UNSTABLE 2U
#define FSIM_ERASE_OUTCOME_COUNT    3U
/* The phase that a torn erase of a profile with a pre-program erase chooses: 0 pre-program, 1
 * erase, or 2 recovery. */
#define FSIM_ERASE_PHASE_COUNT       3U
#define FSIM_ERASE_PHASE_PRE_PROGRAM 0U
#define FSIM_ERASE_PHASE_ERASE       1U
/* The state that each bit of the pre-program phase chooses: 1 is programmed to 0, and 0 keeps its
 * old value. */
#define FSIM_PRE_PROGRAM_BIT_PROGRAMMED  1U
#define FSIM_PRE_PROGRAM_BIT_STATE_COUNT 2U
/* The state that each bit of the erase phase chooses: 0 reads 0, 1 reads 1, and 2 is unstable. */
#define FSIM_ERASE_PHASE_BIT_READS_ONE   1U
#define FSIM_ERASE_PHASE_BIT_UNSTABLE    2U
#define FSIM_ERASE_PHASE_BIT_STATE_COUNT 3U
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
    /* Resolution at first access; see fsim_device_resolve_at_first_access. */
    bool resolve_at_first_access;
    uint32_t max_value_changes;
    uint32_t value_change_count;
    /* The bound on mixed bytes, and the number of bytes that took a mixed outcome. */
    uint32_t max_mixed_bytes;
    uint32_t mixed_byte_count;
    /* Deferred bits of each byte, pending until the byte is first accessed. */
    uint8_t *deferred_masks;
    /* Resolution of interrupted erases at first access; see
     * fsim_device_resolve_erases_at_first_access. The base of a byte whose deferred bits come from
     * an interrupted erase is an fsim_erase_base value; a zeroed array holds FSIM_ERASE_BASE_NONE.
     */
    bool resolve_erases_at_first_access;
    /* Reads hold their drawn values until released; see fsim_device_hold_reads_until_released. */
    bool hold_reads_until_released;
    uint32_t max_erase_deviations;
    uint32_t erase_deviation_count;
    uint8_t *erase_bases;
    /* The hold of each byte's last read value: not zero while the value is held; a zeroed array
     * holds no byte. */
    uint8_t *read_holds;
    /* The last value that a read of each byte drew, as an fsim_last_read value; a zeroed array
     * holds FSIM_LAST_READ_NONE. */
    uint8_t *last_read_values;
    /* The status that the last counted operation returned: OK, POWER_CUT or OPERATION_FAILED. */
    enum fsim_status last_operation_status;
    /* The program capture, or NULL before one is armed. `capture_armed` is set while its operation
     * is pending. */
    struct fsim_program_capture *capture;
    bool capture_armed;
};

/* The state that a program capture keeps: the request of its operation, and the device state before
 * the request. `stored` is set once the request and the state are copied. */
struct fsim_program_capture {
    uint64_t operation_index;
    bool stored;
    size_t address_bytes;
    size_t length_bytes;
    uint8_t *request_bytes;
    uint8_t *storage;
    uint8_t *unstable_masks;
    uint8_t *deferred_masks;
    uint8_t *last_read_values;
    uint8_t *erase_bases;
    uint8_t *read_holds;
    uint8_t *weak_sectors;
    uint64_t *erase_counts;
    struct fsim_stats stats;
    uint32_t value_change_count;
    uint32_t mixed_byte_count;
    uint32_t erase_deviation_count;
    enum fsim_status last_operation_status;
};

/* The program and erase rules of the generic NOR profile: a program keeps a bit only when the
 * stored and the requested bit are set, and an erase sets every byte of the sector. */
void fsim_generic_nor_program(uint8_t *stored_bytes, const uint8_t *requested_bytes,
                              size_t length_bytes, void *context);
void fsim_generic_nor_erase(uint8_t *sector_bytes, size_t sector_size_bytes, void *context);

/* Advances the simulated clock for one operation and reports when it would overflow. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_prepare_operation(const struct fsim_device *device,
                                                                uint64_t nanoseconds_per_unit,
                                                                size_t unit_count,
                                                                uint64_t *next_time_ns_out);

/* Commits one completed operation to the counters and clock. */
void fsim_complete_operation(struct fsim_device *device, uint64_t next_time_ns);

/* Records `status` as the status of the last counted operation and reports the operation to the
 * attached observer. The device counters already include the operation. */
void fsim_notify_operation(struct fsim_device *device, enum fsim_trace_operation operation,
                           uint64_t address_bytes, uint64_t length_bytes, enum fsim_status status);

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

/* Returns true when `profile` has the bit rules of the generic NOR profile, which torn faults
 * require. A program page, an endurance and a pre-program erase do not change the bit rules. */
bool fsim_profile_is_generic_nor(const struct fsim_profile *profile);

/* Returns true when the sector has reached the endurance of the profile. */
bool fsim_sector_is_worn(const struct fsim_device *device, size_t sector_index);

/* Returns true when a sector of the non-empty byte range has reached its endurance. */
bool fsim_range_has_worn_sector(const struct fsim_device *device, size_t address_bytes,
                                size_t length_bytes);

/* Marks as weak each worn sector of the non-empty byte range. */
void fsim_mark_worn_sectors_weak(struct fsim_device *device, size_t address_bytes,
                                 size_t length_bytes);

/* Chooses how an access takes effect. An access that an armed torn fault is due on is torn. Any
 * other access whose target is worn draws one end-of-life outcome from `choices`: it completes as
 * requested or it fails. Any other access is normal. Returns NO_MEMORY, COUNTER_OVERFLOW, or
 * CHOICE_ERROR when the draw fails, with no change to the device. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_select_access_mode(struct choice_driver *choices,
                                                                 bool torn_is_due,
                                                                 bool target_is_worn,
                                                                 enum fsim_access_mode *mode_out);

/* Completes an access of the given mode: a torn access interrupts the device, a failed access
 * returns OPERATION_FAILED and leaves the device powered, and a clean cut after the access
 * interrupts the device with POWER_CUT. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_finish_access(struct fsim_device *device,
                                                            enum fsim_access_mode mode,
                                                            uint64_t next_time_ns,
                                                            bool clean_cut_is_due);

/* Forgets an armed torn fault and its choice driver. */
void fsim_clear_torn_fault(struct fsim_device *device);

/* Copy of the stored, unstable, deferred, last-read and erase-base state of a byte range, kept
 * while a request may still fail. */
struct fsim_snapshot {
    size_t address_bytes;
    size_t length_bytes;
    uint32_t value_change_count;
    uint32_t mixed_byte_count;
    uint32_t erase_deviation_count;
    uint8_t *stored_bytes;
    uint8_t *unstable_masks;
    uint8_t *deferred_masks;
    uint8_t *last_read_values;
    uint8_t *erase_bases;
    uint8_t *read_holds;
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

/* Draws the base of an interrupted erase of a sector from `choices` and defers the bytes of the
 * sector as fsim_device_resolve_erases_at_first_access describes. The device changes only when the
 * draw succeeds. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_defer_interrupted_erase(struct fsim_device *device, size_t sector_index,
                             struct choice_driver *choices);

/* Returns true when each of the `length_bytes` bytes of `masks` is zero. */
bool fsim_mask_range_is_zero(const uint8_t *masks, size_t length_bytes);

/* Reads a byte range in resolution mode. The buffer changes only when every draw succeeds. A range
 * with no deferred and no unstable byte reads as its stored bytes, with no draw and no change of
 * the device. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_materialize_resolving_read(struct fsim_device *device, size_t address_bytes, uint8_t *buffer,
                                size_t length_bytes, struct choice_driver *choices);

/* Clears the deferred bits, the erase bases, the last read values and the holds of a byte range. */
void fsim_clear_resolution_range(struct fsim_device *device, size_t address_bytes,
                                 size_t length_bytes);

/* Runs a program request with `choices` drawing its values, as fsim_program does with the choice
 * driver attached to the device. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_program_with_driver(struct fsim_device *device, size_t address_bytes, const uint8_t *buffer,
                         size_t length_bytes, struct choice_driver *choices);

/* Returns true when an armed program capture takes the operation about to run. */
bool fsim_program_capture_is_due(const struct fsim_device *device);

/* Copies the request and the device state before it into the capture of `device`, and refuses the
 * request with POWER_CUT. The device stays interrupted and the capture is no longer armed. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_program_capture_store(struct fsim_device *device,
                                                                    size_t address_bytes,
                                                                    const uint8_t *buffer,
                                                                    size_t length_bytes);

/* Releases a capture and its copies. Accepts NULL. */
void fsim_program_capture_free(struct fsim_program_capture *capture);

#endif
