#ifndef CHOICE_CHOICE_H
#define CHOICE_CHOICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define CHOICE_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define CHOICE_WARN_UNUSED_RESULT
#endif

enum choice_status {
    CHOICE_STATUS_OK = 0,
    CHOICE_STATUS_INVALID_ARGUMENT = -1,
    CHOICE_STATUS_NO_MEMORY = -2,
    CHOICE_STATUS_EXHAUSTED = -3,
    CHOICE_STATUS_VALUE_OUT_OF_RANGE = -4,
    CHOICE_STATUS_COUNTER_OVERFLOW = -5
};

struct choice_driver;

/* Creates a deterministic pseudorandom driver for `seed`. The caller owns the returned driver and
 * destroys it with `choice_driver_destroy`; clears `driver_out` on failure. Returns
 * INVALID_ARGUMENT for a NULL output and NO_MEMORY if allocation fails. */
CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_random(uint64_t seed, struct choice_driver **driver_out);

/* Creates a deterministic pseudorandom driver for `seed` that answers every pick as the driver of
 * choice_create_random does for the same seed and bounds, and records nothing: choice_get_recorded
 * and choice_get_bounds report no choices, and the driver's memory does not grow with the picks.
 * The caller owns the returned driver and destroys it with `choice_driver_destroy`; clears
 * `driver_out` on failure. Returns INVALID_ARGUMENT for a NULL output and NO_MEMORY if allocation
 * fails. */
CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_random_unrecorded(uint64_t seed, struct choice_driver **driver_out);

/* Creates a replay driver that copies `values`. A NULL sequence is valid only when `value_count` is
 * zero. The caller owns the returned driver and destroys it with `choice_driver_destroy`. Returns
 * INVALID_ARGUMENT, COUNTER_OVERFLOW, or NO_MEMORY when creation fails. */
CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_replay(const uint32_t *values, size_t value_count, struct choice_driver **driver_out);

/* Creates a prefix driver that copies `values`. It returns the values in order, as a replay driver
 * does, and then returns 0 for every later request. It never reports exhaustion. A NULL sequence is
 * valid only when `value_count` is zero. The caller owns the returned driver and destroys it with
 * `choice_driver_destroy`. Returns INVALID_ARGUMENT, COUNTER_OVERFLOW, or NO_MEMORY when creation
 * fails. */
CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_prefix(const uint32_t *values, size_t value_count, struct choice_driver **driver_out);

/* Creates a prefix driver with an answer for one bound. A pick whose bound is `answered_bound`
 * answers `answered_value` and consumes no entry of `values`; every other pick takes the next entry
 * and answers 0 after the last, as choice_create_prefix does. `answered_bound` must be nonzero and
 * `answered_value` must lie below it. A NULL sequence is valid only when `value_count` is zero. The
 * caller owns the returned driver and destroys it with `choice_driver_destroy`; clears `driver_out`
 * on failure. Returns INVALID_ARGUMENT, COUNTER_OVERFLOW, or NO_MEMORY when creation fails. */
CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_prefix_with_answer_for_bound(const uint32_t *values, size_t value_count,
                                           uint32_t answered_bound, uint32_t answered_value,
                                           struct choice_driver **driver_out);

/* Creates a bound-table driver that copies `values`. It answers a pick by its bound, not by its
 * position: `values[i]` answers every pick whose bound is i + 1, and no pick consumes an entry. A
 * pick whose bound lies past the table is refused with EXHAUSTED, which also marks the driver for
 * choice_replay_exhausted, and a pick whose entry is not below its bound is refused with
 * VALUE_OUT_OF_RANGE. An empty table refuses every pick. A NULL table is valid only when
 * `value_count` is zero. The caller owns the returned driver and destroys it with
 * `choice_driver_destroy`; clears `driver_out` on failure. Returns INVALID_ARGUMENT,
 * COUNTER_OVERFLOW, or NO_MEMORY when creation fails. */
CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_by_bound(const uint32_t *values, size_t value_count,
                       struct choice_driver **driver_out);

/* Returns a recorded value in [0, upper_bound), appending it to the driver's recorded sequence.
 * Requires a nonzero bound and non-NULL output. Returns INVALID_ARGUMENT, EXHAUSTED,
 * VALUE_OUT_OF_RANGE, NO_MEMORY, or COUNTER_OVERFLOW; failures preserve output and recorded state.
 * EXHAUSTED also marks the driver for choice_replay_exhausted. */
CHOICE_WARN_UNUSED_RESULT enum choice_status choice_pick(struct choice_driver *driver,
                                                         uint32_t upper_bound, uint32_t *value_out);

/* Returns the choices produced so far. The pointer remains valid until the next choice or destroy.
 * Returns INVALID_ARGUMENT if the driver or either output is NULL. */
CHOICE_WARN_UNUSED_RESULT enum choice_status choice_get_recorded(const struct choice_driver *driver,
                                                                 const uint32_t **values_out,
                                                                 size_t *value_count_out);

/* Returns the upper bound of each choice produced so far, in the order of choice_get_recorded, so
 * that bounds_out[i] is the bound of the choice values_out[i]. The pointer has the lifetime of the
 * recorded values. Returns INVALID_ARGUMENT if the driver or either output is NULL. */
CHOICE_WARN_UNUSED_RESULT enum choice_status choice_get_bounds(const struct choice_driver *driver,
                                                               const uint32_t **bounds_out,
                                                               size_t *bound_count_out);

/* Returns true when a replay driver was asked for a value after its last one, or a bound-table
 * driver for a bound past its table. Random drivers, prefix drivers, replay drivers whose requests
 * all fit their sequence, and bound-table drivers whose bounds all lie in their table, return
 * false. Returns false for NULL. */
bool choice_replay_exhausted(const struct choice_driver *driver);

/* Returns true when a sequence driver refused a value that is not below the bound of its pick. The
 * refused value is not consumed, and the request returned VALUE_OUT_OF_RANGE. A refusal is not an
 * exhaustion: choice_replay_exhausted reports only requests past the last value. Returns false for
 * NULL and for drivers that refused no value. */
bool choice_replay_rejected(const struct choice_driver *driver);

/* Releases a driver and all owned sequences. Accepts NULL. */
void choice_driver_destroy(struct choice_driver *driver);

#endif
