#ifndef SCAN_DEFERRED_CASE_H
#define SCAN_DEFERRED_CASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <scan/scan.h>
#include <scan/target.h>

/* Observes a deferred run at its state checkpoint, after the first instance has been destroyed and
 * before the second cold mount, and only when the first state check passes. `continue_case`
 * receives the flash digest, the digest of the values that the first instance returned for every
 * key of the case's models (`first_values_digest`: the workload key and, after a preload, the
 * filler key), and the value that it returned for the workload key; `value` holds `value_length`
 * bytes when `present` is true. The second cold mount is compared with all of those values, so a
 * state that differs in one of them differs in the digest. Returning false stops the run. When
 * `settle_read_unstable_bytes` is true, the run first settles the read unstable bytes of its
 * device, as fsim_device_settle_read_unstable_bytes does, so that the digest that `continue_case`
 * receives is the digest of the settled flash and the second cold mount reads the settled bytes.
 * The settling does not wait for the answer of `continue_case`: a run that it stops has settled. */
struct scan_checkpoint {
    bool (*continue_case)(void *context, uint64_t flash_digest, uint64_t first_values_digest,
                          const uint8_t *value, size_t value_length, bool present);
    void *context;
    bool settle_read_unstable_bytes;
};

/* Observes each flash operation of a deferred run when the device completes it, from the format of
 * the flash on. `instance` is the one-based number of the library instance last created in the
 * run: 1 formats the flash and runs the update until the cut, and each later cold mount takes the
 * next number. `device` is the run's device, which `operation` may read with
 * fsim_device_get_byte_state but must not change. */
struct scan_operation_watch {
    void (*operation)(void *context, const struct fsim_device *device, uint64_t operation_index,
                      enum fsim_trace_operation operation, uint64_t address_bytes,
                      uint64_t length_bytes, uint32_t instance);
    void *context;
};

/* The outcome of one deferred run. `violation_rule` and `details` are static strings. Both are NULL
 * when the run stopped at a checkpoint or exhausted its choices; `violation_rule` is NULL when the
 * run found no violation. `completed_unit_count` is the number of units that the interrupted
 * program completed, and 0 when no torn program ran. `operations_after_checkpoint` is the number of
 * flash operations after the checkpoint call, and 0 when the run made no checkpoint call.
 * `settled_byte_count` is the number of bytes that the settling of the checkpoint settled, and 0
 * when the checkpoint does not settle and when the run made no checkpoint call. */
struct scan_deferred_result {
    const char *violation_rule;
    const char *details;
    bool stopped;
    bool choices_exhausted;
    uint64_t completed_unit_count;
    uint64_t operations_after_checkpoint;
    uint64_t settled_byte_count;
};

/* Stores in `*indices_out` the one-based operation indices of the program operations of the
 * uninterrupted update, in order, and their count in `*count_out`. The caller frees the array with
 * free; an update without programs stores NULL. The preload plan of `config` is found first, as
 * scan_plan_preload gives it. Returns INVALID_ARGUMENT for NULL arguments, for a geometry the
 * target rejects, and for a preload whose plan is not reached; NO_MEMORY or DEVICE_ERROR when the
 * measurement fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_list_program_targets(const struct scan_target *target,
                                                                   const struct scan_config *config,
                                                                   uint64_t **indices_out,
                                                                   size_t *count_out);

/* Like scan_list_program_targets, with the preload plan `plan` given by the caller, so that a
 * caller that lists many cases finds the plan once. `plan` is ignored without a preload, and a plan
 * that is not reached is refused with INVALID_ARGUMENT. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_list_program_targets_planned(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, uint64_t **indices_out, size_t *count_out);

/* Stores in `*indices_out` the one-based operation indices of the erase operations of the
 * uninterrupted update, in order, and their count in `*count_out`. The caller frees the array with
 * free; an update without erases stores NULL. The preload plan of `config` is found first, as
 * scan_plan_preload gives it. Returns INVALID_ARGUMENT for NULL arguments, for a geometry the
 * target rejects, and for a preload whose plan is not reached; NO_MEMORY or DEVICE_ERROR when the
 * measurement fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_list_erase_targets(const struct scan_target *target,
                                                                 const struct scan_config *config,
                                                                 uint64_t **indices_out,
                                                                 size_t *count_out);

/* Runs the torn-program case at the program operation `cut_operation_index` on a device that
 * resolves interrupted programs at first access with `max_value_changes`. The device is set up
 * before the library formats it. Reads and deferred bits draw from `choices`, and the torn
 * completion choice comes from a random driver seeded with the workload seed plus the operation's
 * offset, as in the eager campaign. `checkpoint` may be NULL. The preload plan of `config` is found
 * first, as scan_plan_preload gives it. Returns INVALID_ARGUMENT for NULL arguments, for an index
 * that is not a program operation of the update, and for a preload whose plan is not reached;
 * NO_MEMORY or DEVICE_ERROR when the run itself fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_deferred_case(const struct scan_target *target, const struct scan_config *config,
                       uint64_t cut_operation_index, uint32_t max_value_changes,
                       struct choice_driver *choices, const struct scan_checkpoint *checkpoint,
                       struct scan_deferred_result *result_out);

/* Like scan_run_deferred_case, with the preload plan `plan` given by the caller. `plan` is ignored
 * without a preload, and a plan that is not reached is refused with INVALID_ARGUMENT. It is
 * scan_run_deferred_case_watched without a watch. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_deferred_case_planned(const struct scan_target *target, const struct scan_config *config,
                               const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                               uint32_t max_value_changes, struct choice_driver *choices,
                               const struct scan_checkpoint *checkpoint,
                               struct scan_deferred_result *result_out);

/* Like scan_run_deferred_case_planned, with each flash operation of the run reported to `watch`.
 * A NULL watch reports nothing; a watch without an operation function is refused with
 * INVALID_ARGUMENT before any flash operation. The watch does not change the run: its result is
 * the result of the same run without a watch. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_run_deferred_case_watched(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, uint64_t cut_operation_index, uint32_t max_value_changes,
    struct choice_driver *choices, const struct scan_checkpoint *checkpoint,
    const struct scan_operation_watch *watch, struct scan_deferred_result *result_out);

/* Runs the torn-erase case at the erase operation `cut_operation_index` of the update, on a device
 * that resolves interrupted programs at first access with `max_value_changes`, and resolves
 * interrupted erases at first access with the bound `config->max_erase_deviations`. A bound of 0
 * allows: the base only, with no draw. The torn erase draws the base of its sector and each outcome
 * from `choices`, so the walk of an exploration covers them. The case records no completed units.
 * The checkpoint and the watch are as in scan_run_deferred_case_watched. Returns INVALID_ARGUMENT
 * for NULL arguments, for an index that is not an erase operation of the update, and for a preload
 * whose plan is not reached; NO_MEMORY or DEVICE_ERROR when the run itself fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_run_deferred_erase_case_watched(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, uint64_t cut_operation_index, uint32_t max_value_changes,
    struct choice_driver *choices, const struct scan_checkpoint *checkpoint,
    const struct scan_operation_watch *watch, struct scan_deferred_result *result_out);

/* The state of one deferred cut, which many runs share: the flash after the update's operations
 * before the cut program request, with the request itself. Each run restores that state and makes
 * its own power cut from it, so a cut is measured once however many runs it makes. A run of a cut
 * gives the outcome that scan_run_deferred_case gives with the same choices. The bound of the
 * value changes is fixed by the cut. */
struct scan_deferred_cut;

/* Creates the state of the cut at `cut_operation_index` under the preload plan `plan` of `config`,
 * with `max_value_changes` as the bound of value changes of every run, and stores it in
 * `*cut_out`. The caller releases it with scan_deferred_cut_destroy. The index must be a program
 * request of the update after the preload. Returns INVALID_ARGUMENT for NULL arguments, for a
 * geometry the target rejects, for a plan that is not reached, and for an index that is not a
 * program request of the update; NO_MEMORY or DEVICE_ERROR when the state cannot be made. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_deferred_cut_create(const struct scan_target *target, const struct scan_config *config,
                         const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                         uint32_t max_value_changes, struct scan_deferred_cut **cut_out);

/* Runs the cut with `choices`, as scan_run_deferred_case runs a cut, and fills `result_out`. The
 * checkpoint may be NULL. Returns NO_MEMORY, DEVICE_ERROR or IO_ERROR when the run itself fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_deferred_cut_run(struct scan_deferred_cut *cut, struct choice_driver *choices,
                      const struct scan_checkpoint *checkpoint,
                      struct scan_deferred_result *result_out);

/* Releases the state of a cut. Accepts NULL. */
void scan_deferred_cut_destroy(struct scan_deferred_cut *cut);

#endif
