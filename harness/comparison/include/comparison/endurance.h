#ifndef COMPARISON_ENDURANCE_H
#define COMPARISON_ENDURANCE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <comparison/comparison.h>
#include <workload/workload.h>

/* The number of consecutive workload operations that the library answers with an I/O error before
 * the measure calls it unusable and stops. A library that can still move its data to another
 * sector gets past a failing sector within a few tries, one per sector that it retires, so eight
 * consecutive errors, half of the sectors of the standard flash, mean that it makes no progress.
 * A different value moves only the stop event and the operations run; it changes none of the
 * events before it. */
#define COMPARISON_ENDURANCE_UNUSABLE_ERROR_COUNT 8U

/* Why a measure stopped: it ran every operation of the cap, a cold restart did not mount, or the
 * library answered COMPARISON_ENDURANCE_UNUSABLE_ERROR_COUNT consecutive operations with an I/O
 * error. */
enum comparison_endurance_stop {
    COMPARISON_ENDURANCE_STOP_OPERATION_CAP = 0,
    COMPARISON_ENDURANCE_STOP_MOUNT_FAILED = 1,
    COMPARISON_ENDURANCE_STOP_UNUSABLE = 2
};

/* The events of a measure, in the order of their records: the first flash operation that the
 * device failed (a worn sector's end-of-life choice), the first workload operation that the
 * library answered with a status the workload does not accept, the first answer that the model of
 * the keys cannot explain, and the stop. */
enum comparison_endurance_event_kind {
    COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION = 0,
    COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR = 1,
    COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT = 2,
    COMPARISON_ENDURANCE_EVENT_STOP = 3,
    COMPARISON_ENDURANCE_EVENT_COUNT = 4
};

/* One event. `operation_index` is the zero-based workload operation during which, or after which,
 * it happened, and `payload_bytes` the key and value bytes of the puts that succeeded up to the
 * end of that operation. The erase count of every sector at that moment is in the row of the event
 * in `comparison_endurance.event_erase_counts`. An event that did not happen has `reached` unset
 * and no other field set. */
struct comparison_endurance_event {
    bool reached;
    uint64_t operation_index;
    uint64_t payload_bytes;
};

/* A measure of the end of a library's life. `operation_cap` is the number of operations of the
 * workload, `operations_run` the number that ran, and `stop_reason` why the run ended. The
 * failed flash operations are the operations that the device failed over the run, and the refused
 * puts the puts that the library refused for lack of space. `event_erase_counts` holds one row of
 * `sector_count` erase counts for each event kind, allocated by the measure. */
struct comparison_endurance {
    uint64_t sector_count;
    uint64_t endurance_erases;
    uint64_t operation_cap;
    uint64_t operations_run;
    enum comparison_endurance_stop stop_reason;
    uint64_t failed_flash_operation_count;
    uint64_t refused_put_count;
    struct comparison_endurance_event events[COMPARISON_ENDURANCE_EVENT_COUNT];
    uint64_t *event_erase_counts;
};

/* Runs the workload of `config` on the library of `library` from freshly formatted flash, with the
 * profile of `config` as it stands, until it has run `config->operation_count` operations, a
 * restart does not mount, or the library is unusable. The operations are drawn by wl_generate_mixed
 * from the seed, the key count and `mix`, whose weights of kinds other than GET, PUT and DELETE
 * must be 0. The cold restarts follow `config->restart_interval`. The end-of-life choices of the
 * worn sectors come from the random driver that the session seeds with the workload seed, so a run
 * replays from its seed.
 *
 * Every key has a model of the states that the library's answers allow: a put or a delete answered
 * with OK fixes the key, one answered with an error leaves the state before or after it, and a put
 * refused for lack of space changes nothing. A get, a delete answered with NOT_FOUND, and the read
 * of every key after each restart are compared with the model; an answer that no allowed state
 * explains is the lost acknowledgement. Errors of the library are data: a status other than OK,
 * NOT_FOUND for a get or a delete, and NO_SPACE for a put is the user-visible error. The unusable
 * stop counts consecutive workload operations answered with an I/O error; the reads after a
 * restart do not count.
 *
 * Writes the measure to `endurance_out`, which the caller releases with
 * comparison_endurance_destroy. Returns INVALID_ARGUMENT for NULL pointers, a missing target, zero
 * keys, zero operations, or a mix with a weight beyond DELETE, a weight sum of 0 for the first
 * three kinds, or more than the generator accepts; NO_MEMORY, DEVICE_ERROR, COUNTER_OVERFLOW when
 * the harness fails; and IO_ERROR when the flash cannot be formatted. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_measure_endurance(const struct comparison_config *config, const struct wl_mix *mix,
                             const struct comparison_library *library,
                             struct comparison_endurance *endurance_out);

/* Returns the name of a stop reason that the record and the tools print: "operation_cap",
 * "mount_failed" or "unusable". Returns NULL for a value that is none of the three. The string is
 * static. */
const char *comparison_endurance_stop_name(enum comparison_endurance_stop reason);

/* Releases the erase counts of a measure and clears it. Accepts NULL. */
void comparison_endurance_destroy(struct comparison_endurance *endurance);

/* Writes one comparison_endurance record, followed by LF, to `stream`: the seed and the key count
 * of `config`, the weights of `mix`, and the finished measure `endurance`, with the fields and the
 * order that docs/record-schema.md defines. An event that did not happen is null. The measure must
 * hold its erase counts, a sector count equal to the geometry of `config`, a stop reason of
 * enum comparison_endurance_stop and the stop event. Returns INVALID_ARGUMENT for NULL pointers or
 * a measure that does not meet that, writing nothing; NO_MEMORY, COUNTER_OVERFLOW, or IO_ERROR when
 * the record cannot be built or written. The caller owns and flushes the stream. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status
comparison_write_endurance_record(FILE *stream, const char *library,
                                  const struct comparison_config *config, const struct wl_mix *mix,
                                  const struct comparison_endurance *endurance);

#endif
