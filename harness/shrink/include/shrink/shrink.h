#ifndef SHRINK_SHRINK_H
#define SHRINK_SHRINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <scan/record.h>
#include <scan/scan.h>

#if defined(__GNUC__) || defined(__clang__)
#define SHRINK_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define SHRINK_WARN_UNUSED_RESULT
#endif

/* The most values that one window of the shortening removes: the draws of one read of one unstable
 * byte, one for each of its 8 bits. */
#define SHRINK_MAX_WINDOW_VALUES 8U

enum shrink_status {
    SHRINK_STATUS_OK = 0,
    SHRINK_STATUS_INVALID_ARGUMENT = -1,
    SHRINK_STATUS_REPLAY_ERROR = -2,
    SHRINK_STATUS_NOT_REPRODUCED = -3
};

/* What one replay of a choice sequence reported. `violation_rule` is the violated rule, or NULL
 * when the replay found no violation. `choices_exhausted` is true when the replayed case asked for
 * a choice after the last value of the sequence, so the replay is not the case that the full
 * sequence records. */
struct shrink_outcome {
    const char *violation_rule;
    bool choices_exhausted;
};

/* Replays the case with the sequence `choices` of `choice_count` values and stores what it reported
 * in `outcome_out`. `choices` may be NULL when `choice_count` is 0. Returns SHRINK_STATUS_OK when
 * the case ran, whatever it found, and SHRINK_STATUS_REPLAY_ERROR when it could not run. */
typedef enum shrink_status (*shrink_replay_function)(void *context, const uint32_t *choices,
                                                     size_t choice_count,
                                                     struct shrink_outcome *outcome_out);

/* Shortens the choice sequence `choices` of `choice_count` values, which reproduces `rule` when
 * replayed through `replay`. The first replay checks that. Then, in this order, and each step keeps
 * a change only when the replay of the changed sequence still reports `rule` without exhausting its
 * choices:
 * - each draw in order that is not 0 is set to 0;
 * - for each width from SHRINK_MAX_WINDOW_VALUES down to 1, a window of that many consecutive
 *   values is removed at each position from the first, and the same position is tried again after
 *   a removal, so that the values after the window move up and a sequence that holds only at
 *   another length, or with its draws on other reads, can be reached;
 * - each draw in order that is not 0 is set to 0 again, since the windows can free one;
 * - trailing draws are removed one at a time.
 * A step never lengthens the sequence. The replay is called at most `SHRINK_MAX_WINDOW_VALUES` plus
 * 3, which is 11, times `choice_count` plus one times: each of the two zeroings, the trimming and
 * the windows of each width make at most `choice_count` replays. The result is the same for the
 * same inputs.
 *
 * The shortened sequence is stored in `shortened_out`, which holds at least `choice_count` values
 * and may be the same array as `choices`; its length is stored in `*shortened_count_out`. The
 * number of replays made is stored in `*replay_count_out` on every return. On a failure
 * `*shortened_count_out` is 0 and `shortened_out` holds unspecified values.
 *
 * Returns INVALID_ARGUMENT for a NULL `replay`, `rule` or output, and for a NULL `choices` or
 * `shortened_out` with a nonzero `choice_count`; REPLAY_ERROR when a replay cannot run; and
 * NOT_REPRODUCED when the first replay does not report `rule` or exhausts its choices. The caller
 * owns every array. */
SHRINK_WARN_UNUSED_RESULT enum shrink_status
shrink_choice_sequence(shrink_replay_function replay, void *context, const char *rule,
                       const uint32_t *choices, size_t choice_count, uint32_t *shortened_out,
                       size_t *shortened_count_out, uint64_t *replay_count_out);

/* One scan case to replay: the arguments of scan_replay_case except the choices. The pointers are
 * borrowed and must stay valid while the case is replayed. */
struct shrink_scan_case {
    const struct scan_target *target;
    const struct scan_config *config;
    enum scan_fault_model fault_model;
    uint64_t cut_operation_index;
};

/* A shrink_replay_function that replays the scan case that `context`, a `struct shrink_scan_case`,
 * describes with scan_replay_case. A replay whose choices ran out reports `choices_exhausted`
 * whatever status the library gave, because a sequence that is too short is an outcome of
 * shrinking. A replay that stopped at a value that is not below the bound of its choice reports no
 * rule and `choices_exhausted` false, with status OK, because the candidate does not reproduce the
 * rule. Returns REPLAY_ERROR for any other failure to run, such as an invalid argument or a cut
 * index that the update does not reach, and INVALID_ARGUMENT for a NULL `context` or `outcome_out`.
 */
SHRINK_WARN_UNUSED_RESULT enum shrink_status
shrink_replay_scan_case(void *context, const uint32_t *choices, size_t choice_count,
                        struct shrink_outcome *outcome_out);

#endif
