#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>

enum choice_driver_mode {
    CHOICE_DRIVER_MODE_RANDOM,
    CHOICE_DRIVER_MODE_RANDOM_UNRECORDED,
    CHOICE_DRIVER_MODE_REPLAY,
    CHOICE_DRIVER_MODE_PREFIX,
    CHOICE_DRIVER_MODE_BY_BOUND
};

struct choice_driver {
    enum choice_driver_mode mode;
    uint64_t random_state;
    uint32_t *replay_values;
    size_t replay_count;
    size_t replay_index;
    bool replay_exhausted;
    bool replay_rejected;
    bool has_answered_bound;
    uint32_t answered_bound;
    uint32_t answered_value;
    uint32_t *recorded_values;
    uint32_t *recorded_bounds;
    size_t recorded_count;
    size_t recorded_capacity;
};

/* Makes room for one more recorded choice and its bound. Both arrays grow together, and a failed
 * growth keeps the arrays that the driver already holds. */
static CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_reserve_recorded(struct choice_driver *driver)
{
    if (driver->recorded_count == SIZE_MAX ||
        driver->recorded_count + 1U > SIZE_MAX / sizeof(*driver->recorded_values)) {
        return CHOICE_STATUS_COUNTER_OVERFLOW;
    }

    const size_t required_count = driver->recorded_count + 1U;
    if (required_count <= driver->recorded_capacity) {
        return CHOICE_STATUS_OK;
    }

    size_t capacity = driver->recorded_capacity == 0U ? 8U : driver->recorded_capacity;
    while (capacity < required_count) {
        if (capacity > SIZE_MAX / 2U) {
            capacity = required_count;
            break;
        }
        capacity *= 2U;
    }
    if (capacity > SIZE_MAX / sizeof(*driver->recorded_values)) {
        capacity = required_count;
    }

    uint32_t *grown_values = realloc(driver->recorded_values, capacity * sizeof(*grown_values));
    if (grown_values == NULL) {
        return CHOICE_STATUS_NO_MEMORY;
    }
    uint32_t *grown_bounds = realloc(driver->recorded_bounds, capacity * sizeof(*grown_bounds));
    if (grown_bounds == NULL) {
        driver->recorded_values = grown_values;
        return CHOICE_STATUS_NO_MEMORY;
    }

    driver->recorded_values = grown_values;
    driver->recorded_bounds = grown_bounds;
    driver->recorded_capacity = capacity;
    return CHOICE_STATUS_OK;
}

static uint32_t choice_next_random_u32(uint64_t *state)
{
    *state += UINT64_C(0x9E3779B97F4A7C15);
    uint64_t value = *state;
    value = (value ^ (value >> 30U)) * UINT64_C(0xBF58476D1CE4E5B9);
    value = (value ^ (value >> 27U)) * UINT64_C(0x94D049BB133111EB);
    value ^= value >> 31U;
    return (uint32_t)value;
}

static uint32_t choice_random_below(uint64_t *state, uint32_t upper_bound)
{
    const uint32_t threshold = (uint32_t)(0U - upper_bound) % upper_bound;
    uint32_t value = 0U;
    do {
        value = choice_next_random_u32(state);
    } while (value < threshold);
    return value % upper_bound;
}

/* Creates a pseudorandom driver of `mode` for `seed`. Shared by the recorded and the unrecorded
 * random drivers. */
static CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_random_mode(uint64_t seed, enum choice_driver_mode mode,
                          struct choice_driver **driver_out)
{
    if (driver_out == NULL) {
        return CHOICE_STATUS_INVALID_ARGUMENT;
    }
    *driver_out = NULL;

    struct choice_driver *driver = calloc(1U, sizeof(*driver));
    if (driver == NULL) {
        return CHOICE_STATUS_NO_MEMORY;
    }
    driver->mode = mode;
    driver->random_state = seed;
    *driver_out = driver;
    return CHOICE_STATUS_OK;
}

CHOICE_WARN_UNUSED_RESULT enum choice_status choice_create_random(uint64_t seed,
                                                                  struct choice_driver **driver_out)
{
    return choice_create_random_mode(seed, CHOICE_DRIVER_MODE_RANDOM, driver_out);
}

CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_random_unrecorded(uint64_t seed, struct choice_driver **driver_out)
{
    return choice_create_random_mode(seed, CHOICE_DRIVER_MODE_RANDOM_UNRECORDED, driver_out);
}

/* Creates a driver of `mode` that copies `values`. Shared by the replay and the prefix drivers. */
static CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_sequence(const uint32_t *values, size_t value_count, enum choice_driver_mode mode,
                       struct choice_driver **driver_out)
{
    if (driver_out == NULL || (value_count > 0U && values == NULL)) {
        if (driver_out != NULL) {
            *driver_out = NULL;
        }
        return CHOICE_STATUS_INVALID_ARGUMENT;
    }
    *driver_out = NULL;
    if (value_count > SIZE_MAX / sizeof(*values)) {
        return CHOICE_STATUS_COUNTER_OVERFLOW;
    }

    struct choice_driver *driver = calloc(1U, sizeof(*driver));
    if (driver == NULL) {
        return CHOICE_STATUS_NO_MEMORY;
    }
    if (value_count > 0U) {
        driver->replay_values = malloc(value_count * sizeof(*values));
        if (driver->replay_values == NULL) {
            free(driver);
            return CHOICE_STATUS_NO_MEMORY;
        }
        memcpy(driver->replay_values, values, value_count * sizeof(*values));
    }
    driver->mode = mode;
    driver->replay_count = value_count;
    *driver_out = driver;
    return CHOICE_STATUS_OK;
}

CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_replay(const uint32_t *values, size_t value_count, struct choice_driver **driver_out)
{
    return choice_create_sequence(values, value_count, CHOICE_DRIVER_MODE_REPLAY, driver_out);
}

CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_by_bound(const uint32_t *values, size_t value_count,
                       struct choice_driver **driver_out)
{
    return choice_create_sequence(values, value_count, CHOICE_DRIVER_MODE_BY_BOUND, driver_out);
}

CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_prefix(const uint32_t *values, size_t value_count, struct choice_driver **driver_out)
{
    return choice_create_sequence(values, value_count, CHOICE_DRIVER_MODE_PREFIX, driver_out);
}

CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_create_prefix_with_answer_for_bound(const uint32_t *values, size_t value_count,
                                           uint32_t answered_bound, uint32_t answered_value,
                                           struct choice_driver **driver_out)
{
    if (driver_out == NULL || answered_bound == 0U || answered_value >= answered_bound) {
        if (driver_out != NULL) {
            *driver_out = NULL;
        }
        return CHOICE_STATUS_INVALID_ARGUMENT;
    }
    const enum choice_status status =
        choice_create_sequence(values, value_count, CHOICE_DRIVER_MODE_PREFIX, driver_out);
    if (status != CHOICE_STATUS_OK) {
        return status;
    }
    (*driver_out)->has_answered_bound = true;
    (*driver_out)->answered_bound = answered_bound;
    (*driver_out)->answered_value = answered_value;
    return CHOICE_STATUS_OK;
}

/* Produces the value of a bound-table driver: the entry `upper_bound - 1`, which no pick consumes.
 * A bound past the table marks the driver exhausted and returns EXHAUSTED. Returns
 * VALUE_OUT_OF_RANGE for an entry that is not below the bound. */
static CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_next_table_value(struct choice_driver *driver, uint32_t upper_bound, uint32_t *value_out)
{
    if (upper_bound > driver->replay_count) {
        driver->replay_exhausted = true;
        return CHOICE_STATUS_EXHAUSTED;
    }
    *value_out = driver->replay_values[upper_bound - 1U];
    if (*value_out < upper_bound) {
        return CHOICE_STATUS_OK;
    }
    driver->replay_rejected = true;
    return CHOICE_STATUS_VALUE_OUT_OF_RANGE;
}

/* Produces the value of a sequence driver. A replay driver is exhausted after its last value; a
 * prefix driver returns 0 from then on. Returns VALUE_OUT_OF_RANGE for a sequence value that does
 * not fit the bound, which the driver does not consume. */
static CHOICE_WARN_UNUSED_RESULT enum choice_status
choice_next_sequence_value(struct choice_driver *driver, uint32_t upper_bound, uint32_t *value_out)
{
    if (driver->mode == CHOICE_DRIVER_MODE_BY_BOUND) {
        return choice_next_table_value(driver, upper_bound, value_out);
    }
    if (driver->has_answered_bound && upper_bound == driver->answered_bound) {
        *value_out = driver->answered_value;
        return CHOICE_STATUS_OK;
    }
    if (driver->replay_index >= driver->replay_count) {
        if (driver->mode == CHOICE_DRIVER_MODE_REPLAY) {
            driver->replay_exhausted = true;
            return CHOICE_STATUS_EXHAUSTED;
        }
        *value_out = 0U;
        return CHOICE_STATUS_OK;
    }
    *value_out = driver->replay_values[driver->replay_index];
    if (*value_out < upper_bound) {
        return CHOICE_STATUS_OK;
    }
    driver->replay_rejected = true;
    return CHOICE_STATUS_VALUE_OUT_OF_RANGE;
}

CHOICE_WARN_UNUSED_RESULT enum choice_status choice_pick(struct choice_driver *driver,
                                                         uint32_t upper_bound, uint32_t *value_out)
{
    if (driver == NULL || value_out == NULL || upper_bound == 0U) {
        return CHOICE_STATUS_INVALID_ARGUMENT;
    }

    uint64_t next_random_state = driver->random_state;
    uint32_t value = 0U;
    const bool from_sequence = driver->mode != CHOICE_DRIVER_MODE_RANDOM &&
                               driver->mode != CHOICE_DRIVER_MODE_RANDOM_UNRECORDED;
    const bool answered_pick = driver->has_answered_bound && upper_bound == driver->answered_bound;
    if (from_sequence) {
        const enum choice_status sequence_status =
            choice_next_sequence_value(driver, upper_bound, &value);
        if (sequence_status != CHOICE_STATUS_OK) {
            return sequence_status;
        }
    } else {
        value = choice_random_below(&next_random_state, upper_bound);
    }

    if (driver->mode != CHOICE_DRIVER_MODE_RANDOM_UNRECORDED) {
        const enum choice_status reserve_status = choice_reserve_recorded(driver);
        if (reserve_status != CHOICE_STATUS_OK) {
            return reserve_status;
        }
        driver->recorded_values[driver->recorded_count] = value;
        driver->recorded_bounds[driver->recorded_count] = upper_bound;
        ++driver->recorded_count;
    }
    if (from_sequence) {
        if (!answered_pick && driver->replay_index < driver->replay_count) {
            ++driver->replay_index;
        }
    } else {
        driver->random_state = next_random_state;
    }
    *value_out = value;
    return CHOICE_STATUS_OK;
}

CHOICE_WARN_UNUSED_RESULT enum choice_status choice_get_recorded(const struct choice_driver *driver,
                                                                 const uint32_t **values_out,
                                                                 size_t *value_count_out)
{
    if (values_out != NULL) {
        *values_out = NULL;
    }
    if (value_count_out != NULL) {
        *value_count_out = 0U;
    }
    if (driver == NULL || values_out == NULL || value_count_out == NULL) {
        return CHOICE_STATUS_INVALID_ARGUMENT;
    }

    *values_out = driver->recorded_values;
    *value_count_out = driver->recorded_count;
    return CHOICE_STATUS_OK;
}

CHOICE_WARN_UNUSED_RESULT enum choice_status choice_get_bounds(const struct choice_driver *driver,
                                                               const uint32_t **bounds_out,
                                                               size_t *bound_count_out)
{
    if (bounds_out != NULL) {
        *bounds_out = NULL;
    }
    if (bound_count_out != NULL) {
        *bound_count_out = 0U;
    }
    if (driver == NULL || bounds_out == NULL || bound_count_out == NULL) {
        return CHOICE_STATUS_INVALID_ARGUMENT;
    }

    *bounds_out = driver->recorded_bounds;
    *bound_count_out = driver->recorded_count;
    return CHOICE_STATUS_OK;
}

bool choice_replay_rejected(const struct choice_driver *driver)
{
    return driver != NULL && driver->replay_rejected;
}

bool choice_replay_exhausted(const struct choice_driver *driver)
{
    return driver != NULL && driver->replay_exhausted;
}

void choice_driver_destroy(struct choice_driver *driver)
{
    if (driver == NULL) {
        return;
    }

    free(driver->recorded_values);
    free(driver->recorded_bounds);
    free(driver->replay_values);
    free(driver);
}
