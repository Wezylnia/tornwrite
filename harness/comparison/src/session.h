#ifndef COMPARISON_SESSION_H
#define COMPARISON_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <comparison/comparison.h>
#include <flashsim/flashsim.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <workload/workload.h>

/* The flash work that one device has performed since it was created, counted by its observer. */
struct comparison_counter {
    struct comparison_flash_work flash;
    uint64_t operation_count;
};

/* One simulated device with one library instance bound to it, and the library's observer. The
 * config and the target are borrowed and must outlive the session, which must not move while it
 * has a device: the device's observer holds its address. */
struct comparison_session {
    const struct comparison_config *config;
    const struct scan_target *target;
    comparison_operation_observer observer;
    void *observer_context;
    struct fsim_device *device;
    struct choice_driver *choices;
    struct choice_driver *cut_choices;
    void *adapter;
    struct comparison_counter counter;
};

/* Creates the device of `config` with its timing and binds the target of `library` to it, without
 * formatting the flash. Each flash operation of the device is counted and then passed to the
 * library's observer, when it has one. Clears `session_out` on failure. Returns INVALID_ARGUMENT
 * for NULL pointers, and NO_MEMORY or DEVICE_ERROR when the device or its driver cannot be
 * created. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_create(const struct comparison_config *config,
                          const struct comparison_library *library,
                          struct comparison_session *session_out);

/* Releases the library instance, the device and the drivers. Accepts a session with no device. */
void comparison_session_destroy(struct comparison_session *session);

/* Binds a new library instance, formats the flash and mounts the empty library. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_format(struct comparison_session *session);

/* Drops the library instance and binds and mounts a new one. With `reopen` set, the device is
 * reopened first, which clears an interruption. The mount status is written to
 * `mount_status_out`; a failed mount is not a harness error. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_remount(struct comparison_session *session, bool reopen,
                           enum scan_status *mount_status_out);

/* Writes the flash work and the simulated time of the device so far to `work_out`. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_snapshot(const struct comparison_session *session,
                            struct comparison_work *work_out);

/* Applies one workload operation through the key-value view of the library and writes the
 * library's status to `status_out`. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_apply(struct comparison_session *session, const struct wl_operation *operation,
                         enum kv_status *status_out);

/* Reads the key `key_id` through the key-value view of the library. Writes the library's status to
 * `status_out`, and the value that it returned and its length to `value_out`, which holds
 * WL_VALUE_BYTES bytes, and `length_out`, when the status is OK. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_get(struct comparison_session *session, uint32_t key_id,
                       uint8_t value_out[WL_VALUE_BYTES], size_t *length_out,
                       enum kv_status *status_out);

/* Reports whether the workload accepts `status` for an operation of `kind`: OK, NOT_FOUND for a
 * get or a delete, and NO_SPACE for a put or a delete. */
bool comparison_status_expected(enum wl_operation_kind kind, enum kv_status status);

/* Writes the erase count of every sector to `counts`, which holds one entry per sector. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_erase_counts(const struct comparison_session *session, uint64_t *counts);

/* Arms a clean cut at the one-based flash operation `operation_index` of the device, which does
 * not start that operation. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_arm_clean_cut(struct comparison_session *session, uint64_t operation_index);

/* Reopens the device after a power cut, which clears the interruption, without binding a new
 * library instance. Returns INVALID_ARGUMENT when the device is not interrupted. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_reopen(struct comparison_session *session);

/* Writes whether the device is interrupted to `interrupted_out`. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_session_interrupted(const struct comparison_session *session, bool *interrupted_out);

/* Returns the work between two snapshots, `after` minus `before`. */
struct comparison_work comparison_work_between(const struct comparison_work *after,
                                               const struct comparison_work *before);

/* Reports whether the workload restarts the library after the operation at `index`, counted from
 * zero: after every restart interval of operations but the last. */
bool comparison_restart_due(const struct comparison_config *config, uint32_t index);

/* Maps a scan status to the comparison status with the same meaning; the library's other
 * failures map to IO_ERROR. */
enum comparison_status comparison_status_from_scan(enum scan_status status);

#endif
