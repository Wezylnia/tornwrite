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

/* Creates a replay driver that copies `values`. A NULL sequence is valid only when `value_count` is
 * zero. The caller owns the returned driver and destroys it with `choice_driver_destroy`. Returns
 * INVALID_ARGUMENT, COUNTER_OVERFLOW, or NO_MEMORY when creation fails. */
CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_replay(const uint32_t *values, size_t value_count, struct choice_driver **driver_out);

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

/* Returns true when a replay driver was asked for a value after its last one. Random drivers, and
 * replay drivers whose requests all fit their sequence, return false. Returns false for NULL. */
bool choice_replay_exhausted(const struct choice_driver *driver);

/* Releases a driver and all owned sequences. Accepts NULL. */
void choice_driver_destroy(struct choice_driver *driver);

#endif
