#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <shrink/shrink.h>

/* The state of one shortening: the replay, the rule to keep, and the replays made so far. */
struct shrink_run {
    shrink_replay_function replay;
    void *context;
    const char *rule;
    uint64_t replay_count;
};

/* Replays `choices` and stores in `*holds_out` whether the replay reports the rule of the run
 * without exhausting its choices. Returns REPLAY_ERROR when the replay cannot run. */
static enum shrink_status shrink_replay_holds(struct shrink_run *run, const uint32_t *choices,
                                              size_t choice_count, bool *holds_out)
{
    struct shrink_outcome outcome = {NULL, false};

    ++run->replay_count;
    if (run->replay(run->context, choices, choice_count, &outcome) != SHRINK_STATUS_OK) {
        return SHRINK_STATUS_REPLAY_ERROR;
    }
    *holds_out = outcome.violation_rule != NULL && !outcome.choices_exhausted &&
                 strcmp(outcome.violation_rule, run->rule) == 0;
    return SHRINK_STATUS_OK;
}

/* Sets each draw that is not 0 to 0, in order, and keeps the zero where the replay still holds. */
static enum shrink_status shrink_zero_draws(struct shrink_run *run, uint32_t *choices,
                                            size_t choice_count)
{
    for (size_t index = 0U; index < choice_count; ++index) {
        const uint32_t kept = choices[index];
        bool holds = false;
        if (kept == 0U) {
            continue;
        }
        choices[index] = 0U;
        const enum shrink_status status = shrink_replay_holds(run, choices, choice_count, &holds);
        if (status != SHRINK_STATUS_OK) {
            return status;
        }
        if (!holds) {
            choices[index] = kept;
        }
    }
    return SHRINK_STATUS_OK;
}

/* Removes each window of `width` values, from the first position on, whose removal leaves a
 * sequence that the replay still holds on, and stores the length that remains. A removal leaves the
 * position as it is, so the window that moves into it is tried next. */
static enum shrink_status shrink_remove_windows(struct shrink_run *run, uint32_t *choices,
                                                size_t *choice_count_inout, size_t width)
{
    size_t choice_count = *choice_count_inout;
    size_t position = 0U;

    while (position + width <= choice_count) {
        uint32_t window[SHRINK_MAX_WINDOW_VALUES];
        const size_t after_window = choice_count - position - width;
        bool holds = false;

        memcpy(window, &choices[position], width * sizeof(*choices));
        memmove(&choices[position], &choices[position + width], after_window * sizeof(*choices));
        const enum shrink_status status =
            shrink_replay_holds(run, choices, choice_count - width, &holds);
        if (status != SHRINK_STATUS_OK) {
            return status;
        }
        if (holds) {
            choice_count -= width;
            continue;
        }
        memmove(&choices[position + width], &choices[position], after_window * sizeof(*choices));
        memcpy(&choices[position], window, width * sizeof(*choices));
        ++position;
    }
    *choice_count_inout = choice_count;
    return SHRINK_STATUS_OK;
}

/* Removes the last draw while the replay of the shorter sequence still holds, and stores the
 * length that remains. */
static enum shrink_status shrink_trim_tail(struct shrink_run *run, const uint32_t *choices,
                                           size_t *choice_count_inout)
{
    size_t choice_count = *choice_count_inout;
    bool holds = true;

    while (choice_count > 0U && holds) {
        const enum shrink_status status =
            shrink_replay_holds(run, choices, choice_count - 1U, &holds);
        if (status != SHRINK_STATUS_OK) {
            return status;
        }
        if (holds) {
            --choice_count;
        }
    }
    *choice_count_inout = choice_count;
    return SHRINK_STATUS_OK;
}

/* Applies the steps of the shortening to the first `*length_inout` values of `choices`, which the
 * replay holds on: zeroing, the windows from the widest to the narrowest, zeroing again and
 * trimming. Stores the length that remains. */
static enum shrink_status shrink_apply_steps(struct shrink_run *run, uint32_t *choices,
                                             size_t *length_inout)
{
    enum shrink_status status = shrink_zero_draws(run, choices, *length_inout);

    for (size_t width = SHRINK_MAX_WINDOW_VALUES; status == SHRINK_STATUS_OK && width > 0U;
         --width) {
        status = shrink_remove_windows(run, choices, length_inout, width);
    }
    if (status == SHRINK_STATUS_OK) {
        status = shrink_zero_draws(run, choices, *length_inout);
    }
    if (status == SHRINK_STATUS_OK) {
        status = shrink_trim_tail(run, choices, length_inout);
    }
    return status;
}

enum shrink_status shrink_choice_sequence(shrink_replay_function replay, void *context,
                                          const char *rule, const uint32_t *choices,
                                          size_t choice_count, uint32_t *shortened_out,
                                          size_t *shortened_count_out, uint64_t *replay_count_out)
{
    if (shortened_count_out != NULL) {
        *shortened_count_out = 0U;
    }
    if (replay_count_out != NULL) {
        *replay_count_out = 0U;
    }
    if (replay == NULL || rule == NULL || shortened_count_out == NULL || replay_count_out == NULL ||
        (choice_count > 0U && (choices == NULL || shortened_out == NULL))) {
        return SHRINK_STATUS_INVALID_ARGUMENT;
    }
    if (choice_count > 0U) {
        memmove(shortened_out, choices, choice_count * sizeof(*choices));
    }

    struct shrink_run run = {replay, context, rule, 0U};
    bool reproduced = false;
    enum shrink_status status = shrink_replay_holds(&run, shortened_out, choice_count, &reproduced);
    if (status == SHRINK_STATUS_OK && !reproduced) {
        status = SHRINK_STATUS_NOT_REPRODUCED;
    }
    size_t length = choice_count;
    if (status == SHRINK_STATUS_OK) {
        status = shrink_apply_steps(&run, shortened_out, &length);
    }
    *replay_count_out = run.replay_count;
    *shortened_count_out = status == SHRINK_STATUS_OK ? length : 0U;
    return status;
}
