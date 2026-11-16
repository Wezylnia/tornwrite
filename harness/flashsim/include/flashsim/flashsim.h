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
    FSIM_STATUS_INVALID_TRACE = -13,
    FSIM_STATUS_OPERATION_FAILED = -14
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
    /* The size of a program page in bytes, or 0 for a part without one. A program must not cross
     * a page boundary. A page is a multiple of the program unit and divides the sector. */
    size_t program_page_bytes;
    /* The number of erases of a sector after which each erase and each program of that sector
     * makes one end-of-life choice, or 0 for a part without an endurance. */
    uint64_t endurance_erases;
    /* True when an erase starts with a pre-program step that sets every bit of the sector to 0. A
     * torn erase of such a profile draws a phase first, as fsim_device_arm_torn_erase describes. */
    bool erase_starts_with_pre_program;
    /* True when a completed program settles the unstable bits it reaches. A program that requests 0
     * for an unstable bit stores 0 and removes the bit's unstable mark, a bit for which it requests
     * 1 stays unstable, and a program into a weak sector is a normal program that draws nothing.
     * The completed units of an interrupted program follow the same rule; its interrupted unit does
     * not. False keeps the rules of the program that does not settle (docs/fault-model.md). A saved
     * image does not hold the flag, so fsim_device_save_image refuses a profile that sets it. */
    bool program_settles_unstable_bits;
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

/* The generic NOR profile whose erase starts with a pre-program step. Its bit rules are those of
 * the generic profile, so torn faults apply to it. */
extern const struct fsim_profile fsim_profile_pre_programming_nor;

/* Creates a device for valid geometry and callbacks. Clears `device_out` on failure. The caller
 * owns the returned handle and must keep `profile->context` valid until destroying the device.
 * Returns INVALID_ARGUMENT, INVALID_GEOMETRY, or NO_MEMORY on failure. A program page that is not a
 * multiple of the program unit, or that does not divide the sector, is an invalid geometry. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_create(const struct fsim_geometry *geometry,
                                                            const struct fsim_profile *profile,
                                                            struct fsim_device **device_out);

/* Copies the geometry configured for `device`. Returns INVALID_ARGUMENT for NULL inputs. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_get_geometry(const struct fsim_device *device, struct fsim_geometry *geometry_out);

/* Returns the program page of the device's profile in bytes, or 0 for a part without one and for a
 * NULL device. */
size_t fsim_device_get_program_page_bytes(const struct fsim_device *device);

/* Reports whether power loss has interrupted `device`. Returns INVALID_ARGUMENT for NULL inputs. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_is_interrupted(const struct fsim_device *device, bool *interrupted_out);

/* Reports the status that the last operation counted by `device` returned: OK, POWER_CUT, or
 * OPERATION_FAILED. It is OK before the first operation. An operation that validation refuses is
 * not counted, so it leaves the value unchanged, and so does an operation that a clean cut stops
 * before it starts. An attached observer reads the value of the operation it is told about. Returns
 * INVALID_ARGUMENT for NULL inputs. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_get_last_operation_status(const struct fsim_device *device,
                                      enum fsim_status *status_out);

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
 * without a driver that case returns CHOICE_ERROR. A profile that settles unstable bits draws
 * nothing for a weak sector, and the program removes the unstable marks of the bits it requests to
 * clear. A profile with a program page refuses a span
 * that crosses a page boundary with INVALID_ARGUMENT. A span that touches a sector whose erase
 * count has reached the endurance of the profile first draws one end-of-life outcome from the
 * attached driver, with CHOICE_ERROR and no change when the draw fails: 0 completes the program,
 * and 1 fails it with a partial state, marks each worn sector of the span weak, and returns
 * OPERATION_FAILED. Returns INVALID_ARGUMENT, OUT_OF_RANGE, ALIGNMENT, COUNTER_OVERFLOW, NO_MEMORY,
 * CHOICE_ERROR, POWER_CUT, DEVICE_INTERRUPTED, or OPERATION_FAILED. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_program(struct fsim_device *device,
                                                      size_t address_bytes, const uint8_t *buffer,
                                                      size_t length_bytes);

/* Erases one in-range sector, increments its erase counter, and clears its weak and unstable
 * markers after full completion. A sector whose erase count has reached the endurance of the
 * profile first draws one end-of-life outcome from the attached driver, with CHOICE_ERROR and no
 * change when the draw fails: 0 completes the erase, and 1 fails it with the partial state of a
 * torn erase, marks the sector weak, increments the counter, and returns OPERATION_FAILED. Returns
 * INVALID_ARGUMENT, OUT_OF_RANGE, COUNTER_OVERFLOW, NO_MEMORY, CHOICE_ERROR, POWER_CUT,
 * DEVICE_INTERRUPTED, or OPERATION_FAILED. */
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
 * remains caller-owned and must stay valid until the target erase call. A profile without a
 * pre-program erase gives each sector bit an erased, unchanged, or unstable state. A profile with
 * one draws a phase first: pre-program, erase, or recovery. The pre-program phase gives each bit an
 * unchanged or programmed state and keeps an unstable bit unstable, the erase phase gives each bit
 * a reads-0, reads-1, or unstable state, and the recovery phase leaves every bit at 1 without a
 * draw. Returns INVALID_ARGUMENT, UNSUPPORTED_PROFILE, or DEVICE_INTERRUPTED. The target erase call
 * can also return NO_MEMORY, COUNTER_OVERFLOW, or CHOICE_ERROR. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_arm_torn_erase(struct fsim_device *device,
                                                                    uint64_t operation_index,
                                                                    size_t sector_index,
                                                                    struct choice_driver *choices);

/* Arms a capture of the program request that becomes the one-based operation `operation_index`.
 * When the device reaches that request, it copies the request and the state before it, refuses the
 * request with POWER_CUT, and stays interrupted, so no byte changes and no operation is counted.
 * Arming again replaces the stored request. Returns INVALID_ARGUMENT when the index is not after
 * the completed operations, when a capture, a clean cut or a torn fault is already armed, and
 * DEVICE_INTERRUPTED when the device is interrupted. NO_MEMORY when the copies cannot be allocated.
 */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_arm_program_capture(struct fsim_device *device,
                                                                         uint64_t operation_index);

/* Reports whether an armed capture has stored its request. Returns INVALID_ARGUMENT for NULL. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_program_capture_stored(const struct fsim_device *device, bool *stored_out);

/* Restores the state that the capture stored, with the device powered and no torn fault armed. The
 * capture keeps its request, so a device may be restored before each replay. Returns
 * INVALID_ARGUMENT when no request is stored. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_restore_program_capture(struct fsim_device *device);

/* Applies the stored request as a torn program at its operation index, as arming a torn program
 * with `torn_choices` and then making the request would. The other draws come from the choice
 * driver attached to the device. Returns POWER_CUT when the torn program interrupts the device, and
 * the status of the torn program otherwise. Requires a restored device, and returns
 * INVALID_ARGUMENT when no request is stored, DEVICE_INTERRUPTED when the device is interrupted,
 * and the errors of fsim_device_arm_torn_program. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_replay_program_capture(struct fsim_device *device, struct choice_driver *torn_choices);

/* Reopens an interrupted device, clearing pending faults while preserving flash bytes, erase
 * counters, weak-sector markers, and unstable-bit markers. Returns INVALID_ARGUMENT for NULL or
 * non-interrupted devices. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_reopen(struct fsim_device *device);

/* Saves a versioned image for the generic NOR profile. The caller owns `path`. Returns
 * INVALID_ARGUMENT, UNSUPPORTED_PROFILE, INVALID_GEOMETRY, COUNTER_OVERFLOW, NO_MEMORY, or IO_ERROR
 * when saving fails. UNSUPPORTED_PROFILE also refuses a profile with a program page, an endurance,
 * a pre-program erase, or a program that settles unstable bits, which the image does not hold. A
 * device in resolution at first access is
 * refused with INVALID_ARGUMENT, because the image does not hold its deferred state. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_save_image(const struct fsim_device *device,
                                                                const char *path);

/* Loads a validated versioned image and creates a new device. Clears `device_out` on failure.
 * Returns INVALID_ARGUMENT, IO_ERROR, INVALID_IMAGE, UNSUPPORTED_PROFILE, or NO_MEMORY. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_load_image(const char *path,
                                                                struct fsim_device **device_out);

/* Switches `device` to resolution at first access. An interrupted program's deferred bits take
 * their outcome from the attached driver when their byte is first accessed, and a read of an
 * unstable byte draws one value shared by its bits. A value may change at most `max_value_changes`
 * times over the life of the device. Returns INVALID_ARGUMENT for a NULL device and for a device
 * that has run an operation. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_resolve_at_first_access(struct fsim_device *device, uint32_t max_value_changes);

/* Sets how many bytes of interrupted programs may take a mixed outcome in resolution at first
 * access. While the device has taken fewer mixed bytes than `max_mixed_bytes`, the state draw of a
 * deferred byte with at least two deferred bits has a fourth outcome, 3, mixed. A mixed byte then
 * draws one more value: which of its deferred bits are programmed, one of the 2^n - 2 subsets of
 * its n deferred bits except none and all. The draw v selects the subset numbered v + 1, where bit
 * i of the number stands for the i-th lowest deferred bit. The programmed bits are cleared, the
 * other deferred bits keep their value, and no bit of a mixed byte is unstable. A byte with one
 * deferred bit has no mixed outcome. With the bound 0, which is the default, the draw is the one of
 * fsim_device_resolve_at_first_access. Returns INVALID_ARGUMENT for a NULL device, for a device
 * that has run an operation, and for a bound above 0 on a device that does not resolve at first
 * access. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_set_max_mixed_bytes(struct fsim_device *device,
                                                                         uint32_t max_mixed_bytes);

/* The base that an interrupted erase draws for the bytes of its sector, in resolution of erases at
 * first access: none for a byte that no interrupted erase defers, erased, or unchanged. */
enum fsim_erase_base {
    FSIM_ERASE_BASE_NONE = 0,
    FSIM_ERASE_BASE_ERASED = 1,
    FSIM_ERASE_BASE_UNCHANGED = 2
};

/* Makes a torn erase resolve at first access, in resolution at first access. The torn erase draws
 * its base from its own driver with the bound 2: 0 erased, 1 unchanged. Each byte of the sector
 * whose stored value is not the erased value keeps that value, becomes deferred in the bits that
 * differ from the erased value, and keeps the base; every other byte takes the base at once, so the
 * erased base clears its unstable marks. The sector is weak until a complete erase. The first
 * access of a deferred byte (a read, a program, or an erase of its sector) draws one outcome from
 * the attached driver with the bound 3 while the device has taken fewer than `max_erase_deviations`
 * deviations: 0 the base, 1 the other result, 2 unstable. The erased result sets the deferred bits
 * and clears the unstable marks of the byte, the unchanged result keeps the byte, and the unstable
 * outcome marks the deferred bits unstable, so that each read draws one value for them. Each
 * outcome other than 0 is one deviation. At the bound the byte takes the base with no draw. A
 * failed erase keeps the per-bit states of its row. Returns INVALID_ARGUMENT for a NULL device, for
 * a device that has run an operation and for a device that does not resolve at first access, and
 * UNSUPPORTED_PROFILE for a profile whose erase starts with a pre-program step. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_resolve_erases_at_first_access(struct fsim_device *device,
                                           uint32_t max_erase_deviations);

/* Stores the base that an interrupted erase drew for the byte at `address_bytes` in `base_out`:
 * none once the byte's first access or a complete erase has cleared it. The query is not an
 * operation: it changes nothing and draws no choice. Returns INVALID_ARGUMENT for NULL inputs and
 * OUT_OF_RANGE for an address at or past the end of the device; `base_out` is unchanged on
 * failure. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_get_erase_base(const struct fsim_device *device, size_t address_bytes,
                           enum fsim_erase_base *base_out);

/* Makes a read of an unstable byte keep the value that an earlier read of the byte drew, in
 * resolution at first access: a byte that has a last read value returns it with no draw, until
 * fsim_device_release_held_reads. A byte that no read has covered draws as usual. Returns
 * INVALID_ARGUMENT for a NULL device, for a device that has run an operation and for a device that
 * does not resolve at first access. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_hold_reads_until_released(struct fsim_device *device);

/* Releases every hold of a device that holds reads: the next read of each byte that has a last
 * read value draws again, under the value-change bound, and holds the drawn value. The bytes, the
 * masks, the last read values and the value-change count stay as they are. The call is not an
 * operation: no counter, clock, armed fault or observer sees it, and it draws no choice. It is
 * allowed in any device state, an interrupted one included, and it changes nothing on a device
 * that does not hold reads. Returns INVALID_ARGUMENT for a NULL device. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_device_release_held_reads(struct fsim_device *device);

/* The value that the reads of a byte last drew for its unstable bits in resolution at first access:
 * none since the byte was last erased, all zeros, or all ones. */
enum fsim_last_read { FSIM_LAST_READ_NONE = 0, FSIM_LAST_READ_ZERO = 1, FSIM_LAST_READ_ONE = 2 };

/* The state of one byte of a device. */
struct fsim_byte_state {
    /* The stored bits. A read returns them, except for the unstable bits. */
    uint8_t stored_value;
    /* The bits for which each read draws a value. */
    uint8_t unstable_mask;
    /* The bits of an interrupted program whose state the first access of the byte draws, in
     * resolution at first access. */
    uint8_t deferred_mask;
    enum fsim_last_read last_read;
};

/* Copies the state of the byte at `address_bytes` into `state_out`. The query is not an operation:
 * it changes nothing, draws no choice, and no counter, clock, armed fault or observer sees it. It
 * is allowed in any device state, an interrupted one included. Returns INVALID_ARGUMENT for NULL
 * inputs and OUT_OF_RANGE for an address at or past the end of the device; `state_out` is
 * unchanged on failure. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_get_byte_state(const struct fsim_device *device, size_t address_bytes,
                           struct fsim_byte_state *state_out);

/* Settles each byte that has unstable bits and a last read value, in resolution at first access:
 * its unstable bits take the value opposite to the one that its last read drew, stop being
 * unstable, and the byte's last read value is cleared, so every later read of the byte returns the
 * settled value without a draw. A byte whose unstable bits no read has covered, a byte without
 * unstable bits, and the deferred bits of a settled byte keep their state. On a device that does
 * not resolve at first access no byte has a last read value, so none is settled. Stores the number
 * of settled bytes in `*settled_count_out`. The call is not an operation: no counter, clock, armed
 * fault or observer sees it, it draws no choice, and it leaves the value-change count as it is. It
 * is allowed in any device state, an interrupted one included. Returns INVALID_ARGUMENT for NULL
 * inputs, and `*settled_count_out` is unchanged on failure. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_settle_read_unstable_bytes(struct fsim_device *device, size_t *settled_count_out);

/* Writes a 64-bit FNV-1a digest of the stored bytes, the unstable and deferred masks, the last read
 * values, the weak-sector flags, the value-change count, and the interrupted flag. Operation counts
 * and simulated time are not included. Returns INVALID_ARGUMENT for NULL inputs. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_get_state_digest(const struct fsim_device *device, uint64_t *digest_out);

/* A copy of a device's flash, its per-byte and per-sector state and its counters, taken by
 * fsim_device_state_take and written back by fsim_device_state_restore. It holds neither the armed
 * faults, nor the attached choice driver or observer, nor the interrupted flag. */
struct fsim_device_state;

/* Copies the state of `device` into a new copy at `state_out`. Returns INVALID_ARGUMENT for NULL
 * arguments, and NO_MEMORY when an allocation fails, with no copy kept. Release the copy with
 * fsim_device_state_free. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_state_take(const struct fsim_device *device, struct fsim_device_state **state_out);

/* Writes a copy back to `device`. Returns INVALID_ARGUMENT for NULL arguments and for a copy taken
 * from a device of another geometry; the device is then unchanged. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_device_state_restore(struct fsim_device *device, const struct fsim_device_state *state);

/* Releases a copy. Accepts NULL. */
void fsim_device_state_free(struct fsim_device_state *state);

#endif
