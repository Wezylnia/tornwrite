#ifndef FLASHSIM_FLASHSIM_H
#define FLASHSIM_FLASHSIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define FSIM_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define FSIM_WARN_UNUSED_RESULT
#endif

struct choice_driver;

enum fsim_status {
    FSIM_STATUS_OK = 0,
    FSIM_STATUS_INVALID_ARGUMENT = -1,
    FSIM_STATUS_INVALID_GEOMETRY = -2,
    FSIM_STATUS_OUT_OF_RANGE = -3,
    FSIM_STATUS_ALIGNMENT = -4,
    FSIM_STATUS_NO_MEMORY = -5,
    FSIM_STATUS_COUNTER_OVERFLOW = -6,
    FSIM_STATUS_INVALID_IMAGE = -7,
    FSIM_STATUS_UNSUPPORTED_PROFILE = -8,
    FSIM_STATUS_IO_ERROR = -9,
    FSIM_STATUS_POWER_CUT = -10,
    FSIM_STATUS_DEVICE_INTERRUPTED = -11,
    FSIM_STATUS_CHOICE_ERROR = -12,
    FSIM_STATUS_INVALID_TRACE = -13
};

struct fsim_geometry {
    size_t sector_size_bytes;
    size_t sector_count;
    size_t read_unit_bytes;
    size_t program_unit_bytes;
};

struct fsim_profile {
    uint8_t erased_value;
    void (*program_bytes)(uint8_t *stored_bytes, const uint8_t *requested_bytes,
                          size_t length_bytes, void *context);
    void (*erase_bytes)(uint8_t *sector_bytes, size_t sector_size_bytes, void *context);
    void *context;
};

struct fsim_timing {
    uint64_t read_ns_per_byte;
    uint64_t program_ns_per_byte;
    uint64_t erase_ns_per_sector;
};

struct fsim_stats {
    uint64_t operation_count;
    uint64_t simulated_time_ns;
};

struct fsim_device;

extern const struct fsim_profile fsim_profile_generic_nor;

/* Creates a device for valid geometry and callbacks. Clears `device_out` on failure. The caller
 * owns the returned handle and must keep `profile->context` valid until destroying the device.
 * Returns INVALID_ARGUMENT, INVALID_GEOMETRY, or NO_MEMORY on failure. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_create(const struct fsim_geometry *geometry,
                                                            const struct fsim_profile *profile,
                                                            struct fsim_device **device_out);

/* Copies the geometry configured for `device`. Returns INVALID_ARGUMENT for NULL inputs. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_get_geometry(const struct fsim_device *device, struct fsim_geometry *geometry_out);

/* Reports whether power loss has interrupted `device`. Returns INVALID_ARGUMENT for NULL inputs. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_is_interrupted(const struct fsim_device *device, bool *interrupted_out);

/* Releases a device and its allocations. Accepts NULL and does not affect profile context
 * ownership. */
void fsim_device_destroy(struct fsim_device *device);

/* Attaches a caller-owned choice driver that resolves unstable bits on reads and weak-sector
 * transitions on programs. NULL detaches it. The device does not own the driver, which must stay
 * valid while attached. Allowed in any device state. Returns INVALID_ARGUMENT for a NULL device. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_set_choice_driver(struct fsim_device *device, struct choice_driver *choices);

/* Reads an aligned in-range byte span. Each marked unstable bit takes a fresh value from the
 * attached driver, and the observed value is not written back. Reading unstable bits with no
 * driver attached returns CHOICE_ERROR. A zero-length request is a no-op and may use a NULL
 * buffer. Returns INVALID_ARGUMENT, OUT_OF_RANGE, ALIGNMENT, COUNTER_OVERFLOW, NO_MEMORY,
 * CHOICE_ERROR, POWER_CUT, or DEVICE_INTERRUPTED. A torn program or erase cannot target a read. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_read(struct fsim_device *device, size_t address_bytes,
                                                   uint8_t *buffer, size_t length_bytes);

/* Programs an aligned in-range byte span using the device profile. A zero-length request is a
 * no-op. Each eligible transition in a weak sector takes its outcome from the attached driver;
 * without a driver that case returns CHOICE_ERROR. Returns INVALID_ARGUMENT, OUT_OF_RANGE,
 * ALIGNMENT, COUNTER_OVERFLOW, NO_MEMORY, CHOICE_ERROR, POWER_CUT, or DEVICE_INTERRUPTED. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_program(struct fsim_device *device,
                                                      size_t address_bytes, const uint8_t *buffer,
                                                      size_t length_bytes);

/* Erases one in-range sector, increments its erase counter, and clears its weak and unstable
 * markers after full completion. Returns INVALID_ARGUMENT, OUT_OF_RANGE, COUNTER_OVERFLOW,
 * NO_MEMORY, CHOICE_ERROR, POWER_CUT, or DEVICE_INTERRUPTED. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_erase_sector(struct fsim_device *device,
                                                           size_t sector_index);

/* Returns the erase count for an in-range sector through `erase_count_out`. Returns
 * INVALID_ARGUMENT for NULL inputs and OUT_OF_RANGE for an invalid sector. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_get_erase_count(const struct fsim_device *device,
                                                              size_t sector_index,
                                                              uint64_t *erase_count_out);

/* Sets the timing rates used by future operations. Returns INVALID_ARGUMENT for NULL inputs. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_set_timing(struct fsim_device *device,
                                                                const struct fsim_timing *timing);

/* Copies operation and simulated-time counters into `stats_out`. Returns INVALID_ARGUMENT for NULL
 * inputs. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_get_stats(const struct fsim_device *device,
                                                               struct fsim_stats *stats_out);

/* Arms one clean cut at a future one-based operation index. `choices` selects whether the target
 * operation completes fully before power is lost or does not start. It cannot coexist with a torn
 * operation. Reopening clears interruption state while preserving flash bytes and counters. Invalid
 * arguments do not consume a choice. Returns INVALID_ARGUMENT, DEVICE_INTERRUPTED, NO_MEMORY,
 * COUNTER_OVERFLOW, or CHOICE_ERROR. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_arm_clean_cut(struct fsim_device *device,
                                                                   uint64_t cut_operation_index,
                                                                   struct choice_driver *choices);

/* Arms a torn program at a future one-based operation index. The choice driver remains caller-owned
 * and must stay valid until the target program call. Completed units form a prefix; each eligible
 * transition in the next unit chooses unchanged, programmed, or unstable. Returns INVALID_ARGUMENT,
 * UNSUPPORTED_PROFILE, or DEVICE_INTERRUPTED. The target program call can also return NO_MEMORY,
 * COUNTER_OVERFLOW, or CHOICE_ERROR. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_arm_torn_program(struct fsim_device *device, uint64_t operation_index,
                             struct choice_driver *choices);

/* Arms a torn erase of `sector_index` at a future one-based operation index. The choice driver
 * remains caller-owned and must stay valid until the target erase call. Each sector bit chooses
 * erased, unchanged, or unstable. Returns INVALID_ARGUMENT, UNSUPPORTED_PROFILE, or
 * DEVICE_INTERRUPTED. The target erase call can also return NO_MEMORY, COUNTER_OVERFLOW, or
 * CHOICE_ERROR. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_arm_torn_erase(struct fsim_device *device,
                                                                    uint64_t operation_index,
                                                                    size_t sector_index,
                                                                    struct choice_driver *choices);

/* Reopens an interrupted device, clearing pending faults while preserving flash bytes, erase
 * counters, weak-sector markers, and unstable-bit markers. Returns INVALID_ARGUMENT for NULL or
 * non-interrupted devices. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_reopen(struct fsim_device *device);

/* Saves a versioned image for the generic NOR profile. The caller owns `path`. Returns
 * INVALID_ARGUMENT, UNSUPPORTED_PROFILE, INVALID_GEOMETRY, COUNTER_OVERFLOW, NO_MEMORY, or IO_ERROR
 * when saving fails. A device in resolution at first read is refused with INVALID_ARGUMENT,
 * because the image does not hold its deferred state. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_save_image(const struct fsim_device *device,
                                                                const char *path);

/* Loads a validated versioned image and creates a new device. Clears `device_out` on failure.
 * Returns INVALID_ARGUMENT, IO_ERROR, INVALID_IMAGE, UNSUPPORTED_PROFILE, or NO_MEMORY. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_load_image(const char *path,
                                                                struct fsim_device **device_out);

/* Switches `device` to resolution at first read. An interrupted program's deferred bits take their
 * outcome from the attached driver when their byte is first accessed, and a read of an unstable
 * byte draws one value shared by its bits. A value may change at most `max_value_changes` times
 * over the life of the device. Returns INVALID_ARGUMENT for a NULL device and for a device that has
 * run an operation. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_resolve_at_first_read(struct fsim_device *device, uint32_t max_value_changes);

/* Writes a 64-bit FNV-1a digest of the stored bytes, the unstable and deferred masks, the last read
 * values, the weak-sector flags, the value-change count, and the interrupted flag. Operation counts
 * and simulated time are not included. Returns INVALID_ARGUMENT for NULL inputs. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_get_state_digest(const struct fsim_device *device, uint64_t *digest_out);

#endif
