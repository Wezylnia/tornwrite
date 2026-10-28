#ifndef SCAN_DEGRADATION_CASE_H
#define SCAN_DEGRADATION_CASE_H

#include <stdint.h>

#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>

/* The number of read values of a degradation run: every read of an unstable byte observes 0 in one
 * run and 1 in the other. */
#define SCAN_DEGRADATION_READ_VALUE_COUNT 2U

/* Runs the degradation case at the program operation `cut_operation_index`: the deferred case, with
 * no value change allowed, in which every deferred byte of the interrupted unit is unstable and
 * every read of an unstable byte before the checkpoint observes `read_value`, 0 or 1. The run
 * answers each draw of the device with a table: the draw of the state of a deferred byte (three
 * states) is answered with the unstable state, and the draw of the value of a read (two values) is
 * answered with `read_value`. The number of completed units comes from the random driver seeded
 * with the workload seed plus the cut's offset, as in the eager campaign, so `config` must not
 * choose it.
 *
 * At the checkpoint, after the first instance has passed its state check and before the second cold
 * mount, every byte that a read observed settles at the opposite of `read_value`
 * (fsim_device_settle_read_unstable_bytes): the read value 0 leaves the bits of an unstable byte
 * set, and the read value 1 leaves them cleared. The second cold mount and the write probe then
 * check the state as in every deferred run. A run whose first state check fails ends there with
 * `settled_byte_count` 0.
 *
 * The device has the generic profile, or the pre-programming profile when `config` asks for it.
 * Neither has an endurance, so no draw of an end-of-life outcome occurs, and the run arms no torn
 * erase and marks no sector weak, so no erase-phase and no weak-sector draw occurs.
 * `plan` is the preload plan of `config`, as in scan_run_deferred_case_planned. Fills `result_out`
 * as the deferred case does, with the number of settled bytes in `settled_byte_count`. Returns
 * INVALID_ARGUMENT for NULL arguments, for a `read_value` of 2 or more, for a `config` that chooses
 * the completed units, for an index that is not a program operation of the update, and for a plan
 * that is not reached; NO_MEMORY or DEVICE_ERROR when the run itself fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_degradation_case(const struct scan_target *target, const struct scan_config *config,
                          const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                          uint32_t read_value, struct scan_deferred_result *result_out);

#endif
