#ifndef SCAN_SCAN_INTERNAL_H
#define SCAN_SCAN_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <jsonl/jsonl.h>
#include <kvapi/kvapi.h>
#include <refmodel/refmodel.h>
#include <scan/record.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <workload/workload.h>

#include "residency.h"

/* Shared by the campaign (scan.c), the case lifecycle (case.c), the checks of a case's state
 * (case_checks.c), the fault cases (fault_cases.c) and the weak-sector case (weak_sector.c). */

/* The generations of the values of the one-key update. SCAN_KEY_CAPACITY holds the workload key and
 * the filler key of a preload. */
enum {
    SCAN_VALUE_OLD_GENERATION = 1,
    SCAN_VALUE_NEW_GENERATION = 2,
    SCAN_PROBE_VALUE_GENERATION = 1,
    SCAN_RESIDENT_VALUE_GENERATION = 1,
    SCAN_KEY_CAPACITY = 2,
    SCAN_BITS_PER_BYTE = 8,
    SCAN_INITIAL_TRACE_CAPACITY = 64
};

/* The torn-erase choice that leaves a bit unchanged, in the numbering of `docs/fault-model.md`. */
#define SCAN_ERASE_BIT_UNCHANGED 1U
/* The phase draw of a torn erase of a profile with a pre-program erase that erases the sector, in
 * the numbering of `docs/fault-model.md`. The bit draws of that phase read each bit's own value. */
#define SCAN_ERASE_PHASE_ERASE 1U

/* One campaign: the library under test, the flash geometry it runs on, and its preload. The filler
 * puts precede each case's update; `preload_before_update` names the preloaded record types. */
struct scan_campaign {
    const struct scan_target *target;
    struct fsim_geometry geometry;
    /* The profile of the devices, as scan_config gives it. */
    bool erase_starts_with_pre_program;
    bool retry_interrupted_update;
    uint32_t filler_put_count;
    bool preload_before_update;
    bool resident_keys;
};

/* One flash operation of the uninterrupted update, in completion order, with the bytes it reads,
 * programs or erases. */
struct scan_update_operation {
    enum fsim_trace_operation kind;
    uint64_t address_bytes;
    uint64_t length_bytes;
    /* Set on an erase of a sector that held a byte not in the erased state before the erase: the
     * reclaiming of written space. Only scan_measure_update sets it. */
    bool erases_programmed_sector;
};

/* The operations of the uninterrupted update. The campaign arms torn faults only on operations of
 * a matching kind, so each entry decides which targets exist. The first entry is operation
 * `base_operation_count + 1` of the flash. */
struct scan_update_trace {
    struct scan_update_operation *operations;
    size_t count;
    size_t capacity;
    bool growth_failed;
    uint64_t base_operation_count;
    /* Set by scan_measure_update with resident keys: the first erase of the update lies in a sector
     * that holds a resident when the update begins. */
    bool first_erase_resident;
};

struct scan_checkpoint;
struct scan_operation_watch;

/* One case of the one-key update. `key` is the workload key, the whole key universe of `before`
 * and `after`. `probe_key` is the key after it, which the workload never writes, and
 * `probe_value` the value of the write probe. */
/* The size of the buffer that holds the details of a restart that ran out of its read budget. */
#define SCAN_READ_BUDGET_DETAILS_BYTES 160U

struct scan_case {
    struct fsim_device *device;
    const struct scan_target *target;
    struct fsim_geometry geometry;
    void *adapter;
    struct ref_model *before;
    struct ref_model *after;
    uint8_t key[WL_KEY_BYTES];
    uint8_t old_value[WL_VALUE_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
    uint8_t probe_key[WL_KEY_BYTES];
    uint8_t probe_value[WL_VALUE_BYTES];
    uint64_t base_operation_count;
    /* Inputs of scan_case_create. When `resolve_at_first_access` is set, the device resolves
     * interrupted programs at first read with `max_value_changes`, before the library formats
     * it. */
    bool resolve_at_first_access;
    uint32_t max_value_changes;
    /* Set with `resolve_at_first_access`: the device holds the values of its reads until a new
     * library instance binds to it. */
    bool hold_reads_until_released;
    /* Inputs of scan_case_create with `resolve_at_first_access`: the device settles the unstable
     * bits of a completed program, takes up to `max_mixed_bytes` mixed bytes, and resolves
     * interrupted erases at first access with `max_erase_deviations` deviations, when that bound is
     * not zero or when `resolve_erases_at_first_access` is set, as an erase case sets it.
     */
    bool program_settles_unstable_bits;
    uint32_t max_mixed_bytes;
    uint32_t max_erase_deviations;
    bool resolve_erases_at_first_access;
    /* The checkpoint of a deferred run, or NULL. `stopped` is set when the checkpoint ends the
     * run. */
    const struct scan_checkpoint *checkpoint;
    bool stopped;
    /* The watch of a deferred run, or NULL, and the number of the library instance last created,
     * from 1. */
    const struct scan_operation_watch *watch;
    uint32_t instance_number;
    /* Set when the checkpoint is called. `operations_at_checkpoint` is the device's operation count
     * at that call. */
    bool checkpoint_reached;
    uint64_t operations_at_checkpoint;
    /* The number of bytes that the settling of the checkpoint settled. */
    uint64_t settled_byte_count;
    /* The details of a restart that ran out of its read budget, written by
     * scan_read_budget_details. */
    char read_budget_details[SCAN_READ_BUDGET_DETAILS_BYTES];
    /* Copied from the campaign: an interrupted update is put again after recovery. */
    bool retry_interrupted_update;
    /* Copied from the campaign: the erase of the device starts with a pre-program step. */
    bool erase_starts_with_pre_program;
    /* The number of live keys at which the library refused a put of a new key or a delete in a
     * measured run, or 0. A recovered store that holds that many keys of the case's models may
     * refuse the write probe's new key with NO_SPACE. */
    size_t full_key_count;
    /* The residency marks of a case with resident keys, and the number of residents put so far. */
    struct scan_residency residency;
    uint32_t resident_count;
};

/* scan.c: the measured update. scan_measure_update runs the update once without a fault and
 * records its operations in `trace_out`, with each erase entry's `erases_programmed_sector` set;
 * the caller frees `trace_out->operations` in every case. scan_operation_sector returns the sector
 * that an erase entry names. scan_record_update_operation is the flash observer that appends each
 * completed operation to the scan_update_trace of its context; operations complete in index order,
 * so the order of observation gives each entry its index, and a list that cannot double without
 * overflowing its allocation size marks the growth as failed. */
void scan_record_update_operation(void *context, uint64_t operation_index,
                                  enum fsim_trace_operation operation, uint64_t address_bytes,
                                  uint64_t length_bytes);
SCAN_WARN_UNUSED_RESULT enum scan_status scan_measure_update(const struct scan_campaign *campaign,
                                                             uint64_t seed,
                                                             struct scan_update_trace *trace_out);
size_t scan_operation_sector(const struct scan_campaign *campaign,
                             const struct scan_update_operation *operation);
/* The state of the flash observer of scan_measure_update: the trace that it fills, the device that
 * it queries, the erased byte of the device profile, and for each sector whether the sector holds a
 * byte that is not erased. `failed` is set when the device refuses a query or a sector index. */
struct scan_measure_observer {
    struct scan_update_trace *trace;
    const struct fsim_device *device;
    uint8_t erased_value;
    size_t sector_size_bytes;
    size_t sector_count;
    bool *sector_holds_programmed;
    bool failed;
};
/* Marks the sectors that hold a byte not in the erased state when the update begins. Returns
 * DEVICE_ERROR when a state query or a sector index is refused. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_mark_preloaded_sectors(struct scan_measure_observer *observer);
/* The flash observer of scan_measure_update. It records the operation with
 * scan_record_update_operation and sets its erases_programmed_sector: an erase reports the state
 * its sector had before the erase. */
void scan_record_measured_operation(void *context, uint64_t operation_index,
                                    enum fsim_trace_operation operation, uint64_t address_bytes,
                                    uint64_t length_bytes);

/* case.c: case lifecycle. scan_case_mount_empty creates the case's device for the campaign's
 * geometry, attaches `choices`, and formats and mounts the library on it. scan_next_operation_index
 * gives the one-based index of the case's next flash operation. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_case_mount_empty(const struct scan_campaign *campaign,
                                                               struct choice_driver *choices,
                                                               struct scan_case *scan_case);
const struct fsim_profile *scan_campaign_profile(const struct scan_campaign *campaign);
void scan_destroy_adapter(struct scan_case *scan_case);
struct kv_store scan_case_store(const struct scan_case *scan_case);
SCAN_WARN_UNUSED_RESULT enum scan_status scan_case_mount(const struct scan_case *scan_case);
void scan_case_destroy(struct scan_case *scan_case);
SCAN_WARN_UNUSED_RESULT enum scan_status scan_case_create(const struct scan_campaign *campaign,
                                                          uint64_t seed,
                                                          struct choice_driver *choices,
                                                          struct scan_case *scan_case);
SCAN_WARN_UNUSED_RESULT enum scan_status scan_case_update(struct scan_case *scan_case);
SCAN_WARN_UNUSED_RESULT enum scan_status scan_create_adapter(struct scan_case *scan_case,
                                                             struct choice_driver *choices);
/* Writes into the case's buffer the details of a restart that ran out of its read budget, and
 * returns them. A target without a read budget gives the rule without its numbers. */
const char *scan_read_budget_details(struct scan_case *scan_case);

SCAN_WARN_UNUSED_RESULT enum scan_status scan_restart_library(struct scan_case *scan_case,
                                                              struct choice_driver *choices);
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_next_operation_index(const struct scan_case *scan_case, uint64_t *index_out);

/* case_checks.c: the checks of a case whose live instance holds the state to check. */
enum scan_state_rule {
    /* Cut atomicity: the store holds the complete state before or after the update. */
    SCAN_STATE_BEFORE_OR_AFTER,
    /* The committed state: the store holds the state after the update. */
    SCAN_STATE_AFTER
};

/* The details a case records for each outcome of its state check. */
struct scan_check_details {
    const char *violation;
    const char *oracle_failure;
    const char *pass;
};

/* Checks the live instance with `state_rule`, then mount determinism by a second cold mount, then
 * the write probe on the instance of the second mount. Sets `*rule_out` to the first check that
 * fails, or NULL when all pass, and `*details_out` to that check's details, or to `details->pass`.
 * The second mount replaces the live instance with a new one on the same flash, attached to
 * `choices`. Returns NO_MEMORY or DEVICE_ERROR when the harness itself fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_check_case_state(struct scan_case *scan_case, struct choice_driver *choices,
                      enum scan_state_rule state_rule, const struct scan_check_details *details,
                      const char **rule_out, const char **details_out);

/* Runs the state check with `state_rule` alone: without the second mount and the write probe. Sets
 * `*rule_out` to the rule of the failing check, or NULL when it passes, and `*details_out` to the
 * details of that outcome. */
void scan_check_state_alone(const struct scan_case *scan_case, enum scan_state_rule state_rule,
                            const struct scan_check_details *details, const char **rule_out,
                            const char **details_out);

/* record.c: maps a record builder status to the scan status with the same meaning. */
enum scan_status scan_status_from_jsonl(enum jsonl_status status);

/* fault_cases.c: the fault cases. scan_write_record writes one record of a case and counts it. */
struct scan_fault_outcome {
    bool triggered;
    const char *rule;
    const char *details;
};

SCAN_WARN_UNUSED_RESULT enum scan_status
scan_write_record(const struct scan_campaign *campaign, FILE *stream, uint64_t seed,
                  uint64_t cut_index, enum scan_fault_model fault,
                  const struct choice_driver *choices, const char *violation_rule,
                  const char *details, struct scan_summary *summary);
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_evaluate_fault(struct scan_case *scan_case, struct choice_driver *choices,
                    uint64_t target_operation_index, struct scan_fault_outcome *outcome_out);
/* Applies the update to a case whose flash may be cut: a rejected update is an error unless a power
 * cut interrupted it. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_apply_update(struct scan_case *scan_case);
/* Checks an update that ran to its end with no cut: the store must hold the state of the complete
 * update, and `operation_count` is the number of flash operations the device has run. Sets
 * `rule_out` and `details_out` as the uninterrupted check does. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_check_uncut(struct scan_case *scan_case, struct choice_driver *choices,
                 uint64_t operation_count, const char **rule_out, const char **details_out);
/* Checks the state that recovery finds after an update that was applied, as scan_evaluate_fault
 * does after its update. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_evaluate_applied_fault(struct scan_case *scan_case, struct choice_driver *choices,
                            uint64_t target_operation_index,
                            struct scan_fault_outcome *outcome_out);
SCAN_WARN_UNUSED_RESULT enum scan_status scan_clean_target(const struct scan_campaign *campaign,
                                                           FILE *stream, uint64_t seed,
                                                           uint64_t offset, uint32_t phase,
                                                           struct scan_summary *summary);
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_torn_program_target(const struct scan_campaign *campaign, FILE *stream, uint64_t seed,
                         uint64_t offset, struct scan_summary *summary);
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_torn_erase_target(const struct scan_campaign *campaign, FILE *stream, uint64_t seed,
                       uint64_t offset, size_t sector, struct scan_summary *summary);
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_nested_recovery_case(const struct scan_campaign *campaign, FILE *stream, uint64_t seed,
                          struct scan_summary *summary);

/* fault_cases.c: creates a case, arms a clean cut at the operation `cut_offset` after the
 * operations of its preload, applies the update, and destroys the library instance. The device
 * is left reopened, with the flash of the cut, and the case's device, models and residency are
 * owned by the caller. Returns DEVICE_ERROR when the cut does not interrupt the update. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_prepare_nested_case(const struct scan_campaign *campaign, uint64_t seed, uint64_t cut_offset,
                         struct choice_driver *choices, struct scan_case *scan_case);

/* fault_cases.c: cuts the first mount of a nested recovery at the operation `offset` after the
 * operations of the adapter that the mount creates, and checks the state that follows. Writes
 * the operation index of the cut to `target_out`, and the rule and details of its outcome. */
enum scan_status scan_check_nested_mount(struct scan_case *scan_case, struct choice_driver *choices,
                                         uint64_t offset, uint64_t *target_out,
                                         const char **rule_out, const char **details_out);

/* The details that a nested recovery violation carries, as fault_cases.c defines them. */
extern const struct scan_check_details scan_nested_details;

/* weak_sector.c: the weak-sector case. scan_sector_bit_count returns the number of bits in one
 * sector, the choices of its marking erase; it returns INVALID_ARGUMENT when that count, or its
 * allocation size, does not fit in size_t. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_sector_bit_count(const struct fsim_geometry *geometry,
                                                               size_t *count_out);
/* weak_sector.c: the draws that keep every bit of a sector in a torn erase of a profile with a
 * pre-program erase. `draws_out` holds 8 * sector_size_bytes + 1 values: the erase phase, then one
 * value per bit, which is the bit's stored value. */
void scan_erase_phase_weak_draws(const uint8_t *stored_bytes, size_t sector_size_bytes,
                                 uint32_t *draws_out);
SCAN_WARN_UNUSED_RESULT enum scan_status scan_weak_sector_case(const struct scan_campaign *campaign,
                                                               FILE *stream, uint64_t seed,
                                                               struct scan_summary *summary);

/* A weak-sector case in two steps. scan_weak_case_prepare stores the old value, marks every sector
 * weak with a torn erase that keeps every bit, attaches `choices`, and mounts a new instance;
 * `*mounted_out` is false when the library does not mount. scan_weak_case_check applies the update
 * to a mounted case and checks it with scan_check_case_state: the committed state when the library
 * accepts the update, cut atomicity when it rejects it. An unmounted case records
 * `recovery_mount_failed`. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_weak_case_prepare(const struct scan_campaign *campaign, uint64_t seed,
                       struct choice_driver *choices, struct scan_case *scan_case,
                       bool *mounted_out);
SCAN_WARN_UNUSED_RESULT enum scan_status scan_weak_case_check(struct scan_case *scan_case,
                                                              struct choice_driver *choices,
                                                              bool mounted, const char **rule_out,
                                                              const char **details_out);

/* replay.c: the torn-program case by offset. scan_torn_program_offset stores in `*offset_out` the
 * offset of the program operation at `cut_operation_index` in the measured update, counted from its
 * first operation as the eager campaign counts offsets. It returns INVALID_ARGUMENT for an index
 * that is not a program operation of the update. scan_run_torn_program_at runs the torn-program
 * case at that index with the choices of `choices`, as the eager campaign runs it. The device
 * settles the unstable bits of its completed programs when `program_settles_unstable_bits` is set,
 * as scan_config gives it. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_torn_program_offset(const struct scan_campaign *campaign, uint64_t seed,
                         uint64_t cut_operation_index, uint64_t *offset_out);
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_torn_program_at(const struct scan_campaign *campaign, uint64_t seed,
                         uint64_t cut_operation_index, bool program_settles_unstable_bits,
                         struct choice_driver *choices, struct scan_replay_result *result_out);

#endif
