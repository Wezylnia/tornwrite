#ifndef COMPARISON_COMPARISON_H
#define COMPARISON_COMPARISON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <kvapi/kvapi.h>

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

#endif
