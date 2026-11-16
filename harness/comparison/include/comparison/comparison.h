#ifndef COMPARISON_COMPARISON_H
#define COMPARISON_COMPARISON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <oracle/oracle.h>
#include <scan/scan.h>

#if defined(__GNUC__) || defined(__clang__)
#define COMPARISON_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define COMPARISON_WARN_UNUSED_RESULT
#endif

/* Results of the comparison functions. Success is zero. */
enum comparison_status {
    COMPARISON_STATUS_OK = 0,
    COMPARISON_STATUS_INVALID_ARGUMENT = -1,
    COMPARISON_STATUS_NO_MEMORY = -2,
    COMPARISON_STATUS_DEVICE_ERROR = -3,
    COMPARISON_STATUS_IO_ERROR = -4,
    COMPARISON_STATUS_COUNTER_OVERFLOW = -5,
    COMPARISON_STATUS_NO_CUT_STEP = -6
};

/* Cut position j, from 1 to COMPARISON_CUT_POSITION_COUNT, lies at the j-th of
 * COMPARISON_CUT_DIVISIONS equal parts of the workload. */
#define COMPARISON_CUT_DIVISIONS      17U
#define COMPARISON_CUT_POSITION_COUNT 16U

/* A percentile is the sample of rank ceil(NUMERATOR * count / DENOMINATOR) in sorted order. */
#define COMPARISON_PERCENTILE_NUMERATOR   99U
#define COMPARISON_PERCENTILE_DENOMINATOR 100U

/* Ratios are reported in thousandths, and payloads are counted in mebibytes. */
#define COMPARISON_MILLI     1000U
#define COMPARISON_MIB_BYTES 1048576U

/* Flash work of one step or one run: the erase, program and read calls, and the bytes programmed
 * and read. */
struct comparison_flash_work {
    uint64_t erase_count;
    uint64_t program_count;
    uint64_t program_bytes;
    uint64_t read_count;
    uint64_t read_bytes;
};

/* Work and simulated time of one step: its flash work, its flash operation count and the
 * simulated time it took. */
struct comparison_work {
    struct comparison_flash_work flash;
    uint64_t operation_count;
    uint64_t simulated_time_ns;
};

/* The kinds of step: the three workload operations and the restart of the library. The kind count
 * sizes the per-kind arrays. */
enum comparison_step_kind {
    COMPARISON_STEP_GET = 0,
    COMPARISON_STEP_PUT = 1,
    COMPARISON_STEP_DELETE = 2,
    COMPARISON_STEP_RESTART = 3,
    COMPARISON_STEP_KIND_COUNT = 4
};

/* One step of a measured run. `operation_index` is the zero-based workload operation of the step,
 * and a restart follows the operation with that index. `status` is the key-value status of a
 * workload operation, and OK for a restart. `first_operation` is the number of flash operations
 * that precede the step, counted after the store was formatted. */
struct comparison_step {
    uint64_t operation_index;
    uint64_t first_operation;
    struct comparison_work work;
    enum comparison_step_kind kind;
    enum kv_status status;
};

/* The mean and the percentile of the simulated time of one kind of step, with the worst time. The
 * mean is rounded down; with no samples every field is zero. */
struct comparison_latency {
    uint64_t count;
    uint64_t mean_ns;
    uint64_t p99_ns;
    uint64_t worst_ns;
};

/* Returns the workload operation index from which the cut of position `position` is searched,
 * floor(position * operation_count / COMPARISON_CUT_DIVISIONS). The position is not checked. */
uint64_t comparison_cut_threshold(uint32_t position, uint32_t operation_count);

/* Finds the step that holds the cut of position `position` (from 1 to
 * COMPARISON_CUT_POSITION_COUNT): the first step in order that is a put with status OK, that
 * wrote at least one flash operation and whose operation index is at or after the threshold. Writes
 * its index to `step_index_out`, which is unchanged on failure. Returns INVALID_ARGUMENT for NULL
 * pointers, a NULL step array with a nonzero count, or a position outside 1 to
 * COMPARISON_CUT_POSITION_COUNT; NO_CUT_STEP when no step qualifies. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_find_cut_step(const struct comparison_step *steps, size_t step_count,
                         uint32_t operation_count, uint32_t position, size_t *step_index_out);

/* Returns the one-based flash operation at which the cut of `step` lies: the operation at the
 * middle of the step, first_operation + ceil(operation_count / 2). The step must have flash
 * operations. */
uint64_t comparison_cut_operation_index(const struct comparison_step *step);

/* Computes the count, the mean, the 99th percentile and the worst of `samples`, which it sorts in
 * place. Returns INVALID_ARGUMENT for a NULL output, or NULL samples with a nonzero count, and
 * COUNTER_OVERFLOW when the sum of the samples does not fit in 64 bits. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_latency_from_samples(uint64_t *samples, size_t sample_count,
                                struct comparison_latency *latency_out);

/* Writes the program bytes per payload byte, in thousandths, to `milli_out`. Returns
 * INVALID_ARGUMENT for a NULL output or a zero payload, and COUNTER_OVERFLOW when the product does
 * not fit in 64 bits. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_amplification_milli(uint64_t program_bytes, uint64_t payload_bytes,
                                     uint64_t *milli_out);

/* Writes the erases per mebibyte of payload, in thousandths, to `milli_out`. Returns
 * INVALID_ARGUMENT for a NULL output or a zero payload, and COUNTER_OVERFLOW when the product does
 * not fit in 64 bits. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_erases_per_mib_milli(uint64_t erase_count, uint64_t payload_bytes, uint64_t *milli_out);

/* Estimates the workload operations that the most worn sector lasts: endurance times the operation
 * count, divided by the largest erase count of a sector in the run. Sets `bounded_out` to false,
 * and `lifetime_out` to zero, when no sector was erased. Returns INVALID_ARGUMENT for NULL
 * outputs, and COUNTER_OVERFLOW when the product does not fit in 64 bits. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_lifetime_operations(uint64_t endurance_erases, uint64_t operation_count,
                               uint64_t max_sector_erase_count, uint64_t *lifetime_out,
                               bool *bounded_out);

/* One simulated flash and the workload that runs on it: the geometry, the chip profile and its
 * timing, the workload seed, the number of keys, the number of operations and the restart interval
 * of the cold restarts, or zero for none. The profile is copied; its context must stay valid while
 * a run lasts. */
struct comparison_config {
    struct fsim_geometry geometry;
    struct fsim_profile profile;
    struct fsim_timing timing;
    uint64_t workload_seed;
    uint32_t key_count;
    uint32_t operation_count;
    uint32_t restart_interval;
};

struct scan_target;

/* Receives one flash operation of a device that a measure creates, after the measure has counted
 * it: its one-based index on that device, its kind, its first byte and its length (an erase gives
 * its sector), and the status that the device returned for it. Each device of a measure starts
 * again at index 1, in the order in which the measure creates its devices. `context` is the
 * library's observer context. */
typedef void (*comparison_operation_observer)(void *context, uint64_t operation_index,
                                              enum fsim_trace_operation operation,
                                              uint64_t address_bytes, uint64_t length_bytes,
                                              enum fsim_status status);

/* A storage library under comparison: its scan target, which declares the number of keys that its
 * design holds, and an optional observer of the flash operations of every device that a measure
 * creates for it, with the context passed to it. A NULL observer observes nothing; the observer
 * does not change a measure's outcome. */
struct comparison_library {
    const struct scan_target *target;
    comparison_operation_observer observer;
    void *observer_context;
};

/* The erase counts of the sectors over a workload: the number of sectors, the endurance of the
 * profile, the sum of the erases, and the smallest and largest erase count of one sector. */
struct comparison_wear {
    uint64_t sector_count;
    uint64_t endurance_erases;
    uint64_t total_erase_count;
    uint64_t min_sector_erase_count;
    uint64_t max_sector_erase_count;
};

/* A measured run. `steps` holds `step_count` steps in order. `total` is the work from the end of
 * formatting to the end of the workload. `restart_count` counts the restart steps,
 * `refused_put_count` the puts that the library refused for lack of space, and `payload_bytes` the
 * key and value bytes of the puts that succeeded. The largest works hold each field's largest value
 * over the puts and over the restarts. */
struct comparison_run {
    struct comparison_step *steps;
    size_t step_count;
    struct comparison_work total;
    uint64_t restart_count;
    uint64_t refused_put_count;
    uint64_t payload_bytes;
    struct comparison_latency latency[COMPARISON_STEP_KIND_COUNT];
    struct comparison_flash_work largest_put_work;
    struct comparison_flash_work largest_restart_work;
    struct comparison_wear wear;
};

/* Runs the workload of `config` on the library of `library` from freshly formatted flash: every
 * operation, with the cold restart that follows it when one is due, each as one step with its
 * work. Writes the run to `run_out`, which the caller releases with comparison_run_destroy.
 * Returns INVALID_ARGUMENT for NULL pointers, a missing target or an empty workload; NO_MEMORY,
 * DEVICE_ERROR, or COUNTER_OVERFLOW when the harness or a sum fails; and IO_ERROR when the library
 * answers an operation with a status that the workload does not accept, or a restart does not
 * mount. A get or a delete of an absent key and a put that finds no space are accepted. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_measure_run(const struct comparison_config *config,
                       const struct comparison_library *library, struct comparison_run *run_out);

/* Releases the steps of a run and clears the run. Accepts NULL. */
void comparison_run_destroy(struct comparison_run *run);

/* One power cut of a measured run and the recovery after it. `step_index` is the step that the cut
 * interrupts, and `cut_operation_index` the one-based flash operation of the cut, counted from the
 * end of formatting. `interrupted_operation_count` is the number of flash operations that the
 * interrupted step completed before the cut. `interrupted_status` is the status of the operation
 * that the cut interrupts.
 * `mount_status` is the status of the mount after the power loss. `probed` is set when that mount
 * succeeded; then `probe_status` is the status of the probe write. `recovery_work` is the work of
 * the mount. */
struct comparison_recovery {
    uint32_t cut_position;
    size_t step_index;
    uint64_t cut_operation_index;
    uint64_t interrupted_operation_count;
    enum kv_status interrupted_status;
    enum scan_status mount_status;
    struct comparison_work recovery_work;
    bool probed;
    enum kv_status probe_status;
};

/* Cuts the power at the middle flash operation of the put that holds cut position `cut_position`
 * of the measured run `run`, which `config` and `library` produced, and recovers the flash. Writes
 * the outcome to `recovery_out`. Returns INVALID_ARGUMENT for NULL pointers, a run without steps,
 * or a position outside 1 to COMPARISON_CUT_POSITION_COUNT; NO_CUT_STEP when the run has no put
 * that holds the position; and NO_MEMORY, DEVICE_ERROR, or IO_ERROR when the harness fails, when
 * the replay before the cut answers differently from the run, or when the cut does not interrupt
 * the device. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_measure_recovery(const struct comparison_config *config,
                            const struct comparison_library *library,
                            const struct comparison_run *run, uint32_t cut_position,
                            struct comparison_recovery *recovery_out);

/* The kind of the cut of a progress measure: a clean power cut, or a torn program whose unstable
 * bytes are resolved at their first access. A zeroed outcome is a clean cut. */
enum comparison_cut_kind { COMPARISON_CUT_CLEAN = 0, COMPARISON_CUT_TORN = 1 };

/* The largest count of interrupted recoveries that comparison_measure_recovery_progress accepts. */
#define COMPARISON_PROGRESS_MAX_INTERRUPTIONS 64U

/* The budget divisor of the progress records: each interrupted recovery may do half the flash
 * operations of the reference recovery, rounded up. */
#define COMPARISON_PROGRESS_BUDGET_DIVISOR 2U

/* The check of the store after the final recovery of a progress measure, with the atomicity rule of
 * oracle_check_cut_atomicity. `checked` is false when the final mount failed and nothing was read.
 * Otherwise `rule` is the rule that the check found broken, or ORACLE_RULE_NONE. `execution_failed`
 * is set when a store read failed during the check; then `rule` is ORACLE_RULE_NONE and
 * `store_status` is the status of the read that the check judged first. `store_status` is the
 * status that the oracle reports with the rule otherwise. `keys_checked` is the number of workload
 * keys read once. */
struct comparison_progress_oracle {
    bool checked;
    enum oracle_rule rule;
    bool execution_failed;
    enum kv_status store_status;
    uint32_t keys_checked;
};

/* The recovery of one power cut after a count of interrupted recoveries. A recovery is a mount
 * after the device is reopened and, when the mount succeeds, the probe write.
 * `reference_work` is the work of a recovery of the cut that nothing interrupts, and
 * `budget_operation_count` is its flash operations divided by `budget_divisor`, rounded up: the
 * power is cut in each interrupted recovery after that many operations. `interrupted_count` is the
 * number of recoveries that the power cut, at most `interruption_count`, and `interrupted_work`
 * their summed work. `interrupted_works[i]` is the work of the i-th of them, in run order.
 * `finished_within_budget` is set when a recovery finished before its cut; that
 * recovery is then the final one. `final_work`, `mount_status`, `probed` and `probe_status`
 * describe the final recovery, which runs without a cut. */
struct comparison_recovery_progress {
    uint32_t cut_position;
    size_t step_index;
    uint64_t cut_operation_index;
    uint32_t interruption_count;
    enum comparison_cut_kind cut_kind;
    uint32_t budget_divisor;
    struct comparison_work reference_work;
    uint64_t budget_operation_count;
    uint32_t interrupted_count;
    struct comparison_work interrupted_work;
    struct comparison_work interrupted_works[COMPARISON_PROGRESS_MAX_INTERRUPTIONS];
    bool finished_within_budget;
    struct comparison_work final_work;
    enum scan_status mount_status;
    bool probed;
    enum kv_status probe_status;
    struct comparison_progress_oracle oracle;
};

/* Cuts the power where comparison_measure_recovery cuts it for `cut_position`, and measures the
 * reference recovery on that flash. Then cuts the same put again on a new device and runs
 * `interruption_count` recoveries, each cut after the budget of `budget_divisor`, then the final
 * recovery, as comparison_recovery_progress describes. Writes the outcome to `progress_out`.
 * Returns INVALID_ARGUMENT for NULL pointers, a run without steps, a position outside 1 to
 * COMPARISON_CUT_POSITION_COUNT, a count above COMPARISON_PROGRESS_MAX_INTERRUPTIONS, or a zero
 * divisor; COUNTER_OVERFLOW when the cut after a budget does not fit the flash operation counter;
 * and the other statuses of comparison_measure_recovery. On INVALID_ARGUMENT and NO_CUT_STEP
 * `progress_out` is unchanged; on the other failures it holds the position, the count, the divisor
 * and the fields measured before the failure. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status comparison_measure_recovery_progress(
    const struct comparison_config *config, const struct comparison_library *library,
    const struct comparison_run *run, uint32_t cut_position, uint32_t interruption_count,
    uint32_t budget_divisor, struct comparison_recovery_progress *progress_out);

/* Writes one comparison_progress_oracle record of the final recovery of `progress`, followed by LF,
 * to `stream`. The record names `library` and gives the cut, the count and the outcome of the check
 * in `progress->oracle`. Returns INVALID_ARGUMENT for NULL pointers, and NO_MEMORY,
 * COUNTER_OVERFLOW, or IO_ERROR when the record cannot be built or written. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_progress_oracle_record(FILE *stream, const char *library,
                                        const struct comparison_config *config,
                                        const struct comparison_recovery_progress *progress);

/* Writes one comparison_step record, followed by LF, to `stream`. `step_index` is the position of
 * the step in its run. Returns INVALID_ARGUMENT for NULL pointers; NO_MEMORY, COUNTER_OVERFLOW, or
 * IO_ERROR when the record cannot be built or written. The caller owns and flushes the stream. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_step_record(FILE *stream, const char *library,
                             const struct comparison_config *config, size_t step_index,
                             const struct comparison_step *step);

/* Writes one comparison_recovery record, followed by LF, to `stream`. The status rules are those
 * of comparison_write_step_record. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_recovery_record(FILE *stream, const char *library,
                                 const struct comparison_config *config,
                                 const struct comparison_recovery *recovery);

/* Writes one comparison_recovery_progress record, followed by LF, to `stream`. The probe status is
 * null when the final recovery's mount failed. An interrupted count above
 * COMPARISON_PROGRESS_MAX_INTERRUPTIONS is INVALID_ARGUMENT; the other status rules are those of
 * comparison_write_step_record. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_recovery_progress_record(FILE *stream, const char *library,
                                          const struct comparison_config *config,
                                          const struct comparison_recovery_progress *progress);

/* Writes one comparison_wear record, followed by LF, to `stream`. The lifetime is null when no
 * sector was erased. The status rules are those of comparison_write_step_record. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_wear_record(FILE *stream, const char *library,
                             const struct comparison_config *config,
                             const struct comparison_wear *wear);

/* Writes one comparison_run record, followed by LF, to `stream`. The ratios are null when the
 * payload is zero. The status rules are those of comparison_write_step_record. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_run_record(FILE *stream, const char *library,
                            const struct comparison_config *config,
                            const struct comparison_run *run);

struct fkv_flash_port;

/* The usable capacity of a library at the workload sizes. `keys_stored` counts the keys that the
 * library stored before it refused one, and `status_at_stop` is the status of that refusal, or OK
 * when the measure reached `key_cap` first. `key_limit` is the key limit that the library declares,
 * or zero when it declares none. `usable_bytes` is the key and value bytes of the stored keys. */
struct comparison_capacity {
    uint64_t key_cap;
    uint64_t keys_stored;
    enum kv_status status_at_stop;
    uint32_t key_limit;
    uint64_t usable_bytes;
};

/* One row of the flashkv bound: the engine's worst-case flash work of one kind of operation, and
 * the largest flash work observed in the run for that kind. `observed_run` is false when the
 * adapter does not run the operation kind; the observed work is then zero. */
struct comparison_bound_row {
    struct comparison_flash_work bound;
    /* The simulated time of `bound` under the timing of the run: its erases at the erase time of a
     * sector, its programmed bytes at the program time of a byte and its read bytes at the read
     * time of a byte, in nanoseconds. */
    uint64_t bound_simulated_time_ns;
    bool observed_run;
    struct comparison_flash_work observed_worst;
};

/* The flashkv bound of a run: the write, the close, the open, and the open of any content. */
struct comparison_flashkv_bound {
    struct comparison_bound_row write;
    struct comparison_bound_row close;
    struct comparison_bound_row open;
    struct comparison_bound_row open_any_content;
};

/* Measures the usable capacity of the library of `library` at the workload sizes: it stores keys
 * from key id zero, with one value each, until the library refuses one or the measure reaches the
 * key cap. Writes the result to `capacity_out`. Returns INVALID_ARGUMENT for NULL pointers, and
 * the statuses of comparison_measure_run for a failed library call or harness failure. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_measure_capacity(const struct comparison_config *config,
                            const struct comparison_library *library,
                            struct comparison_capacity *capacity_out);

/* Computes the flashkv bound of the run `run` from the engine's worst-case cost on `port`, the
 * simulated time of each row under `timing`, and the observed worst work of each operation kind:
 * the largest put and restart of the run, and the largest mount of the `recovery_count` recoveries.
 * The close row is not run by the adapter. Returns INVALID_ARGUMENT for NULL pointers, and
 * DEVICE_ERROR when the engine rejects the geometry. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status comparison_flashkv_bound_compute(
    const struct fkv_flash_port *port, const struct comparison_run *run,
    const struct comparison_recovery *recoveries, size_t recovery_count,
    const struct fsim_timing *timing, struct comparison_flashkv_bound *bound_out);

/* Writes one comparison_capacity record, followed by LF, to `stream`. The status rules are those of
 * comparison_write_step_record. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_capacity_record(FILE *stream, const char *library,
                                 const struct comparison_capacity *capacity);

/* Writes one comparison_flashkv_bound record for the row named `operation`, followed by LF, to
 * `stream`. The status rules are those of comparison_write_step_record. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_flashkv_bound_record(FILE *stream, const char *library,
                                      const struct comparison_config *config, const char *operation,
                                      const struct comparison_bound_row *row);

/* Fills `config_out` with the standard configuration of the comparison for `seed`: the flash of 16
 * sectors of 4096 bytes with the timing and the endurance of the esp32-spi-nor board and no program
 * page, and the workload of 24 keys, 2000 operations and a cold restart after every 50 operations.
 * Returns INVALID_ARGUMENT for a NULL output, and DEVICE_ERROR when the board is missing. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_standard_config(struct comparison_config *config_out, uint64_t seed);

/* Writes the records of one seed of the comparison to `stream`: the run record, one step record per
 * step, the wear record, one recovery record per cut position and, when `port` is not NULL, the
 * four rows of the flashkv bound. Every record names `library_name`. Returns INVALID_ARGUMENT for
 * NULL pointers other than `port`, and otherwise the statuses of comparison_measure_run,
 * comparison_measure_recovery, comparison_flashkv_bound_compute and the record writers. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status comparison_write_seed_records(
    FILE *stream, const char *library_name, const struct comparison_library *library,
    const struct comparison_config *config, const struct fkv_flash_port *port);

/* Writes the recovery progress records of one seed of the comparison to `stream`: it measures the
 * run, then for each cut position, in order, the progress after 1, 2, 4 and 8 interrupted
 * recoveries, one comparison_recovery_progress record and one comparison_progress_oracle record
 * each. Every record names `library_name`
 * and holds the budget divisor `budget_divisor`, the divisor of the reference recovery's flash
 * operations. Returns INVALID_ARGUMENT for NULL pointers and a zero divisor, and otherwise the
 * statuses of comparison_measure_run, comparison_measure_recovery_progress and the record writer.
 */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_progress_records(FILE *stream, const char *library_name,
                                  const struct comparison_library *library,
                                  const struct comparison_config *config, uint32_t budget_divisor);

#endif
