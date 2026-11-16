#ifndef SCAN_REPLAY_H
#define SCAN_REPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <scan/record.h>
#include <scan/scan.h>

struct choice_driver;
struct scan_target;

/* The outcome of one replayed case. `violation_rule` is NULL when the recovered state passed. Both
 * strings are static. `cut_triggered` is false for a weak-sector case, which has no cut.
 * `choices_exhausted` is true when the case asked for a choice after the last value of the
 * sequence, so the replay is not the recorded case; it is set even when the replay fails.
 * `choice_rejected` is true when a value of the sequence is not below the bound of the choice it
 * answers, so the replay stopped there without consuming it. It is set even when the replay fails.
 */
struct scan_replay_result {
    bool cut_triggered;
    const char *violation_rule;
    const char *details;
    bool choices_exhausted;
    bool choice_rejected;
};

/* A byte range that a replay reads from the device of its case right after the update, before the
 * recovery mount. `bytes_out` is a buffer of `length_bytes` bytes that the caller owns, and the
 * read writes the stored value of each byte from `address_bytes` on. `captured` is set once the
 * read has run. */
struct scan_replay_byte_range {
    uint64_t address_bytes;
    uint64_t length_bytes;
    uint8_t *bytes_out;
    bool captured;
};

/* Runs one campaign case alone: the update of `config->workload_seed` under `fault_model`, at the
 * one-based operation `cut_operation_index` of the flash. `choices` is the choice sequence of a
 * scan record in call order; the case consumes it exactly as the campaign did. A clean cut, a torn
 * program or a torn erase cuts that operation; a torn erase finds its sector from the measured
 * update, as the campaign does. A weak-sector case marks every sector weak, and its update must
 * start at that operation. Returns INVALID_ARGUMENT for null arguments, a geometry the target does
 * not support, a zero index, a fault model the campaign does not record (a retry campaign records
 * no weak-sector case), a torn erase at an operation that is not an erase of the update, a
 * weak-sector update that starts elsewhere, a cut index the flash has already passed, or a preload
 * whose plan is not reached; NO_MEMORY; DEVICE_ERROR; or the status of an update that no power cut
 * interrupted. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_replay_case(const struct scan_target *target, const struct scan_config *config,
                 enum scan_fault_model fault_model, uint64_t cut_operation_index,
                 const uint32_t *choices, size_t choice_count,
                 struct scan_replay_result *result_out);

/* Runs the case of scan_replay_case and, when `range` is not NULL, reads the stored bytes of
 * `range` from the device right after the update, before recovery mounts. The read only queries the
 * device, so the outcome is the one scan_replay_case reports. Returns INVALID_ARGUMENT for the
 * refusals of scan_replay_case, for a range that is empty, has no buffer, or reaches past the end
 * of the device, and for a weak-sector case with a range, which has no update to read after;
 * DEVICE_ERROR when the device refuses a read. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_replay_case_with_range(const struct scan_target *target, const struct scan_config *config,
                            enum scan_fault_model fault_model, uint64_t cut_operation_index,
                            const uint32_t *choices, size_t choice_count,
                            struct scan_replay_byte_range *range,
                            struct scan_replay_result *result_out);

/* Runs the torn-program case at the program operation `cut_operation_index` of the update, with the
 * choices of `choices`, which the caller creates. The case consumes them as the eager campaign's
 * torn-program case does, so a driver seeded as that campaign seeds it reproduces its outcome.
 * Returns INVALID_ARGUMENT for null arguments, a geometry the target does not support, a zero
 * index, an index that is not a program operation of the update, and a preload whose plan is not
 * reached; NO_MEMORY or DEVICE_ERROR when the run fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_torn_program_case(const struct scan_target *target, const struct scan_config *config,
                           uint64_t cut_operation_index, struct choice_driver *choices,
                           struct scan_replay_result *result_out);

#endif
