#ifndef UNSTABLE_BIT_UNSTABLE_BIT_COMPARE_H
#define UNSTABLE_BIT_UNSTABLE_BIT_COMPARE_H

#include <stddef.h>
#include <stdint.h>

#include <scan/scan.h>

/* The violating records kept per target, and the byte size of one record line with its zero. */
#define UNSTABLE_BIT_MAX_KEPT_RECORDS 4U
#define UNSTABLE_BIT_RECORD_BYTES     2048U

/* Result of a comparison call. UNSTABLE_BIT_STATUS_OK is zero; every failure is negative. */
enum unstable_bit_status {
    UNSTABLE_BIT_STATUS_OK = 0,
    UNSTABLE_BIT_STATUS_INVALID_ARGUMENT = -1,
    UNSTABLE_BIT_STATUS_IO_ERROR = -2,
    UNSTABLE_BIT_STATUS_SCAN_FAILED = -3,
    UNSTABLE_BIT_STATUS_RECORD_TOO_LONG = -4,
    UNSTABLE_BIT_STATUS_TOO_MANY_VIOLATIONS = -5,
    UNSTABLE_BIT_STATUS_RECORDS_DISAGREE = -6
};

/* The default campaign of one target: its record and violation counts, and the violating records as
 * whole JSON Lines records, in the order the campaign wrote them. */
struct unstable_bit_side {
    uint64_t record_count;
    uint64_t violation_count;
    size_t kept_record_count;
    char kept_records[UNSTABLE_BIT_MAX_KEPT_RECORDS][UNSTABLE_BIT_RECORD_BYTES];
};

struct unstable_bit_comparison {
    struct unstable_bit_side flashdb;
    struct unstable_bit_side engine;
};

/* Runs the default campaign of FlashDB and of the flashkv engine with the same configuration and
 * stores both results in comparison_out. The engine's counts are over its own update's cuts, under
 * the same seed, geometry and fault model. Returns INVALID_ARGUMENT for a NULL argument, IO_ERROR
 * when a temporary stream cannot be made, SCAN_FAILED when a campaign fails, RECORD_TOO_LONG when a
 * violating record does not fit its buffer, TOO_MANY_VIOLATIONS when more violating records than
 * UNSTABLE_BIT_MAX_KEPT_RECORDS are written, and RECORDS_DISAGREE when the violating records
 * written do not match the summary's violation count. */
enum unstable_bit_status unstable_bit_compare(const struct scan_config *config,
                                              struct unstable_bit_comparison *comparison_out);

#endif
