#ifndef MAINTENANCE_MAINTENANCE_H
#define MAINTENANCE_MAINTENANCE_H

#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <scan/target.h>
#include <workload/workload.h>

#if defined(__GNUC__) || defined(__clang__)
#define MAINTENANCE_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define MAINTENANCE_WARN_UNUSED_RESULT
#endif

enum maintenance_status {
    MAINTENANCE_STATUS_OK = 0,
    MAINTENANCE_STATUS_INVALID_ARGUMENT = -1,
    MAINTENANCE_STATUS_NO_MEMORY = -2,
    MAINTENANCE_STATUS_DEVICE_ERROR = -3,
    MAINTENANCE_STATUS_IO_ERROR = -4,
    MAINTENANCE_STATUS_COUNTER_OVERFLOW = -5
};

/* The rules that this module adds to the oracle's: the names that a violation carries. */
#define MAINTENANCE_RULE_COLLECT_CHANGED_CONTENT     "collect_changed_content"
#define MAINTENANCE_RULE_SNAPSHOT_MISMATCH           "snapshot_mismatch"
#define MAINTENANCE_RULE_ABORTED_TRANSACTION_VISIBLE "aborted_transaction_visible"
/* The rule of a library that does not mount after a power cut; the scan campaigns name it the same
 * way. */
#define MAINTENANCE_RULE_RECOVERY_MOUNT_FAILED "recovery_mount_failed"

/* The first rule that a run violated: its name, a static string that is an oracle rule name or one
 * of the rules above, the one-based number of the workload operation whose check failed, and a
 * static explanation. The check of the final state, after the last operation, records the
 * operation count, the number of the last operation, although its own check passed. `rule` is
 * NULL, `operation` 0 and `details` NULL when no rule was violated. */
struct maintenance_violation {
    const char *rule;
    uint64_t operation;
    const char *details;
};

/* One run: the flash geometry (generic NOR profile), the workload seed, the number of keys, the
 * number of operations and the mix of operation kinds of wl_generate_mixed. */
struct maintenance_config {
    struct fsim_geometry geometry;
    uint64_t workload_seed;
    uint32_t key_count;
    uint32_t operation_count;
    struct wl_mix mix;
    /* The number of keys put in order, keys 0 to preload_key_count - 1, before the operations of
     * the mix. 0 puts none. It cannot exceed key_count. */
    uint32_t preload_key_count;
};

/* What a run did, indexed by `enum wl_operation_kind`: the operations that it executed and the
 * operations that it skipped because the library lacks them (a collect, a snapshot check, or a
 * transaction with its begin, its operations and its ending). A put, a delete, a commit or a
 * collect that the library refused with NO_SPACE counts as executed as well. `refused_put_count`
 * counts the puts, top-level or inside a transaction, that the library refused with NO_SPACE, and
 * `refused_commit_count` the commits that it refused with NO_SPACE, each followed by the abort of
 * the transaction. */
struct maintenance_summary {
    uint64_t executed_count[WL_OPERATION_KIND_COUNT];
    uint64_t skipped_count[WL_OPERATION_KIND_COUNT];
    uint64_t refused_put_count;
    uint64_t refused_commit_count;
    struct maintenance_violation violation;
};

/* Runs the mixed workload of `config` on the library of `target`, from freshly formatted flash and
 * without a fault, against a reference model. Each executed operation is applied to the model as
 * its status says; a get, a put or a delete that the model contradicts, and the whole state after a
 * put, a delete, a restart, a collect, a commit or an abort, are compared with the model by the
 * oracle, and a violation names its oracle rule. Three rules are the module's own: after a collect
 * the content differs from before, a snapshot read differs from the model at the snapshot's take
 * (checked at the take and, for the held snapshot, at the next snapshot check), and after an abort,
 * or after the abort that follows a refused commit, the store differs from the model. A restart
 * drops the held snapshot. The run stops at the first violation. A library without a maintenance
 * member skips the operations that need it, and the model ignores them.
 *
 * Fills `summary_out` for every return except INVALID_ARGUMENT for NULL arguments, a geometry that
 * the target does not support, zero keys or zero operations, and a mix that wl_generate_mixed
 * refuses. Returns NO_MEMORY, DEVICE_ERROR when the device, the library instance, its format or its
 * mount fails, and IO_ERROR when the library answers a call with a status that a fault-free run
 * does not allow: anything but OK, NOT_FOUND for a get or a delete, and NO_SPACE for a put, a
 * delete, a transaction put, a commit or a collect. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_run(const struct scan_target *target, const struct maintenance_config *config,
                struct maintenance_summary *summary_out);

#endif
