# Record Schema

## Encoding

Records use UTF-8 JSON Lines: one JSON object per line, terminated by LF. Field order is the order listed below. Numbers are non-negative decimal JSON integers unless stated otherwise. Strings use standard JSON escaping. A schema change that adds, removes, renames, or changes a field increments `schema_version`; readers reject unsupported versions.

The record writers use the `jsonl` builder. It validates every text field as UTF-8, escapes JSON quotes, backslashes, and control bytes, and rejects a value placed where JSON does not allow it. A record is written only when it is complete, and invalid input writes no bytes. Each successful write appends one LF-terminated record; the caller owns and flushes the stream. `flashsim` writes `flash_operation` and `trace_replay_result` records, `scan` writes `scan_result` records, `explore` writes `explore_result` records, and `double_read` writes `double_read_event` and `double_read_site` records. Booleans are the JSON literals `true` and `false`.

The random choice driver advances SplitMix64 from its 64-bit seed by `0x9E3779B97F4A7C15`, applies the standard xor/multiply mixing constants `0xBF58476D1CE4E5B9` and `0x94D049BB133111EB`, and uses each generated value's low 32 bits. Rejection sampling removes modulo bias below the requested bound. The same seed and bound sequence produce the same choices. Replay consumes the recorded sequence in order and rejects exhausted sequences or values outside the requested bound; recorded choices remain the authoritative replay input.

## Flash operation record

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `flash_operation` | Record discriminator. |
| `operation_index` | unsigned 64-bit integer | One-based index of a validated flash operation. |
| `operation` | string enum | `read`, `program`, or `erase`. |
| `address_bytes` | unsigned 64-bit integer | Byte offset from the beginning of the device. |
| `length_bytes` | unsigned 64-bit integer | Requested operation length in bytes. |
| `result` | signed integer | Zero on success or a negative module error. |

Every field is required. An erase record uses the first byte address and total erased length. The record does not include user payload bytes; choice records and workload inputs provide replay data.

`replay_scan` with the word `trace` writes the flash operations of the replayed case as `flash_operation` records, in the order they ran, to the file that the word names. An operation that a power cut interrupted, a clean cut after it, a torn program or a torn erase, returned the power-cut status, so its record has the `result` `-10`. An operation that a worn sector failed returned the operation-failed status, so its record has the `result` `-14`. Every other record has the `result` `0`. A clean cut before an operation stops it from running, so that operation has no record and the next operation takes its index. `trace_recovery_progress` writes the same records for the replay of one recovery progress measure ([comparison.md](comparison.md)).

A reader of a trace, `fsim_trace_replay`, takes one record per line, ended by LF or, for the last line, by the end of the file. It accepts the fields in the order above with white space between tokens, strings without escapes, and numbers as written by the writer: unsigned decimal integers without a sign or a leading zero, and a `result` that is zero or negative and fits in 32 bits. It refuses a line of more than 511 bytes, a line with a NUL byte, another `schema_version` or `record_type`, an `operation_index` of 0 and a `length_bytes` of 0.

## Trace replay result record

`replay_trace` writes one `trace_replay_result` record for the replay of a trace on a device that has run no operation. A record whose `result` is 0 is applied: a read reads its range, a program writes zero bytes over its range, and an erase erases its sector, because the trace holds no payload bytes. A record whose `result` is not 0 is counted and not applied, because its partial effect is not in the trace.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `trace_replay_result` | Record discriminator. |
| `operation_count` | unsigned 64-bit integer | Records that were applied. |
| `read_count` | unsigned 64-bit integer | Applied reads. |
| `program_count` | unsigned 64-bit integer | Applied programs. |
| `erase_count` | unsigned 64-bit integer | Applied erases. |
| `nonzero_result_count` | unsigned 64-bit integer | Records whose `result` is not 0, counted and not applied. |
| `simulated_time_ns` | unsigned 64-bit integer | Simulated time of the applied operations, at the timing that the replay was given. |
| `sector_erase_counts` | array of unsigned 64-bit integers | Erase count of each sector, in sector order. |

Every field is required. `operation_count` is the sum of `read_count`, `program_count` and `erase_count`. The record is written only when every record of the trace parses, fits the geometry and is accepted by the device.

## Scan result record

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `scan_result` | Record discriminator. |
| `library` | string | Adapter identifier, such as `littlefs`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation where the cut occurs. |
| `fault_model` | string enum | `clean_cut`, `torn_program`, `torn_erase`, or `weak_sector`. |
| `choice_sequence` | array of unsigned 32-bit integers | Recorded values returned by the choice driver, in call order. |
| `violation_rule` | string or `null` | Violated oracle rule, or `null` when no violation occurs. |
| `details` | string | Short explanation of the observed outcome. |

Every field is required. A campaign run with the word `pre-programming-nor` writes the same fields, and the record does not name its profile, so `replay_scan` and `shrink_choices` take that word to reproduce it. A successful run uses an empty `choice_sequence` only when the selected model makes no choices. Timestamps, machine-local paths, and plan-tracking fields are not part of schema v1.

`shrink_choices` writes one record of this type for the shortened case, with the shortened `choice_sequence` and the `violation_rule` and `details` of the replay of that sequence; its `record_type` follows the words `retry` and `preload` as a campaign's does.

A retry campaign writes the same fields, in the same order, with `record_type` `scan_retry_result`. Its
checks are described in [`scan-campaign.md`](scan-campaign.md#retrying-the-interrupted-update).

A preloaded campaign writes the same fields with `record_type` `scan_preload_result`, and with the retry
`scan_preload_retry_result`. Its filler puts are described in
[`scan-campaign.md`](scan-campaign.md#preloading-the-update).

A preloaded campaign with resident keys (the word `resident-keys`, which needs `preload`) writes the same
fields with `record_type` `scan_resident_preload_result`, and with the retry
`scan_resident_preload_retry_result`.

A campaign whose cases choose the completed units of the interrupted program writes the same fields with
`record_type` `scan_units_result`, with the retry `scan_units_retry_result`, with the preload
`scan_units_preload_result`, and with the preload and the retry `scan_units_preload_retry_result`. A units
campaign excludes resident keys and collection.

A preloaded campaign whose filler puts follow the collection plan (the `preload_collection` flag of the
uncut record) writes the same fields with `record_type` `scan_collection_preload_result`, and with the retry
`scan_collection_preload_retry_result`. It requires the preload and excludes resident keys.

A campaign writes its records in this order: the clean-cut, torn-program and torn-erase cases of each operation of the update, then the weak-sector case, then the nested recovery case. In schema v1 the nested recovery record has `fault_model` `clean_cut`; its `cut_operation_index` is the first flash operation of the recovery mount, where the second cut is armed, and its `choice_sequence` holds the phase of the update's cut and the phase of the recovery cut. It is recognised by its place, the last record of a campaign. `replay_scan` given its fields runs a plain clean cut, which is a different case.

## Uncut run record

One record that the tool of a campaign writes first in the campaign's output file, before the records of its
cases. It is the uncut run of the workload: the update runs to its end with no cut, and the uninterrupted check
of the scan campaign compares the store with the state of a complete update. The record carries the family of
the campaign as fields, so it can be grouped with the records of that family; the campaign's own records are
unchanged.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `2` | Record schema version. |
| `record_type` | string, `scan_uncut_result` | Record discriminator. |
| `library` | string | Adapter identifier, such as `littlefs`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `cut_operation_index` | `null` | No cut is made. |
| `fault_model` | string, `none` | No fault is injected. |
| `choice_sequence` | array of unsigned 32-bit integers | Recorded values returned by the choice driver of the check, in call order; empty when the check draws none. |
| `violation_rule` | string or `null` | Violated oracle rule, or `null` when no violation occurs. |
| `details` | string | Short explanation of the observed outcome, from the uninterrupted check. |
| `retry_interrupted_update` | boolean | Whether the campaign puts an interrupted update again after recovery. |
| `preload_before_update` | boolean | Whether filler puts precede the update. |
| `choose_completed_units` | boolean | Whether the campaign's cases choose the completed units of an interrupted program. |
| `resident_keys` | boolean | Whether the preloaded campaign puts resident keys. |
| `preload_collection` | boolean | Whether the filler puts follow the collection plan. |

Every field is required. The record is written only when the campaign's update runs; a campaign whose preload is
not reached writes no uncut record, because it writes no case records either.

The analysis takes the family of every case record of a campaign file from this record, which is the first line of
the file. A campaign file holds one uncut record, so its flags cover every case record in it.

## Campaign end record

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `2` | Record schema version. |
| `record_type` | string, `scan_campaign_end` | Record discriminator. |
| `library` | string | Adapter identifier, such as `littlefs`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `record_count` | unsigned 64-bit integer | Case records that the campaign wrote, as its summary counts them. |
| `violation_count` | unsigned 64-bit integer | Case records of the campaign that name a violated rule. |

The tool writes this record last in the campaign's output file, after the case records, and only when the campaign
completes without an error. The analysis accepts a clean-cut no-violation verdict only from a file whose closing record
is present and whose case records match its two counts. A file without the record, or with counts that differ, does
not establish that its campaign has no violation.

The nested recovery case is the clean-cut case record that follows the weak-sector case record. The analysis leaves it
out of the clean-cut verdict and reports it apart, per store and workload family, as the nested verdict. A campaign
with a cut range or a retry writes no weak-sector case record, so it has no nested record, and its last clean cut stays
a single cut.

## Explore result record

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `2` | Record schema version. |
| `record_type` | string, `explore_result` | Record discriminator. |
| `library` | string | Adapter identifier, such as `littlefs`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation where the cut occurs. |
| `cut_kind` | string, `program` or `erase` | Kind of the cut: a torn program, or an interrupted erase. |
| `max_value_changes` | unsigned 32-bit integer | Value changes that the device may make over a run, counted over all its unstable bytes together. |
| `max_runs_per_case` | unsigned 64-bit integer | Runs that the case may make before it stops. |
| `state_pruning` | boolean | Whether a run that reaches a checkpoint state an earlier run reached, with other choices before the checkpoint, stops there. |
| `retry_interrupted_update` | boolean | Whether the case puts the interrupted update again after recovery. The record type `explore_retry_result` names this flag. |
| `preload_before_update` | boolean | Whether filler puts precede the update. The record type names this flag with `preload`. |
| `choose_completed_units` | boolean | Whether the case chooses the number of units that its interrupted program completes. The record type names this flag with `units`. |
| `resident_keys` | boolean | Whether the preloaded case puts resident keys, which its update never rewrites. The record type does not name this flag. |
| `preload_collection` | boolean | Whether the filler puts follow the collection plan rather than the erase plan. The record type does not name this flag. |
| `program_settles_unstable_bits` | boolean | Whether a completed program settles the unstable bits it reaches, as the device profile of [the fault model](fault-model.md) does. |
| `max_mixed_bytes` | unsigned 32-bit integer | Deferred bytes that may take a mixed outcome in resolution at first access, or `0` for none. |
| `max_erase_deviations` | unsigned 32-bit integer | Deviations from their base that the bytes of an interrupted erase may take in resolution at first access. `0` allows no deviation: the bytes take their base. |
| `hold_reads_until_released` | boolean | Whether a read of an unstable byte keeps its last value until a library instance mounts. |
| `run_count` | unsigned 64-bit integer | Runs made for the case. |
| `pruned_run_count` | unsigned 64-bit integer | Runs stopped at a checkpoint state an earlier run reached with other choices before the checkpoint. |
| `state_count` | unsigned 64-bit integer | Distinct checkpoint states reached by the case. |
| `violating_run_count` | unsigned 64-bit integer | Runs that violated an oracle rule. |
| `first_violation_run` | unsigned 64-bit integer | One-based number of the first violating run, or `0` when no run violated a rule. |
| `complete` | boolean | `true` when the exploration ended before the run limit. With pruning on, every continuation of every checkpoint state that a run reached first has been run. |
| `violation_rule` | string or `null` | Oracle rule violated by the first violating run, or `null`. |
| `details` | string | Details of the first violating run, or `no explored run violated an oracle rule`. |
| `choice_sequence` | array of unsigned 32-bit integers | Choices of the first violating run, in call order; empty when no run violated a rule. |

Every field is required. The replay and sampling tools read schema version 2 only: a record of version 1
has none of the workload and switch fields, and they refuse it. A campaign writes one record for each operation of the update of the record's `cut_kind` (each program operation, or each erase operation with the `erase` word), in the order of those operations. The record holds no times.

A run with the retry writes the same fields, in the same order, with `record_type` `explore_retry_result`.
Its cases put the interrupted update again after recovery, as [`scan-campaign.md`](scan-campaign.md#retrying-the-interrupted-update) describes.

An exploration with the preload writes the same fields with `record_type` `explore_preload_result`, and
with the retry `explore_preload_retry_result`. Its cases run after the filler puts of
[`scan-campaign.md`](scan-campaign.md#preloading-the-update).

An exploration whose cases choose the completed units of the interrupted program writes the same fields
with the word `units` after the first word of its record type: `explore_units_result`,
`explore_units_retry_result`, `explore_units_preload_result` and `explore_units_preload_retry_result`.
The `choice_sequence` of such a record starts with the number of completed units, as
[`exploration.md`](exploration.md#what-an-exploration-covers) describes.

The words `settle`, `mixed-bytes`, `erase-deviations` and `hold-reads` set the four switch fields of the
record, as [`exploration.md`](exploration.md#the-switches-of-an-exploration) describes. A record of an
exploration without them has `false` and `0` in those fields. The words `resident-keys` and `collection`
set the fields `resident_keys` and `preload_collection`, so that the record names the workload family of
its exploration.

## Double-read event record

One event of the double-read checker on the bytes of the torn program of one deferred run.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `double_read_event` | Record discriminator. |
| `library` | string | Adapter identifier, such as `littlefs`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation where the torn program is cut. |
| `max_value_changes` | unsigned 32-bit integer | Value changes that the device may make over the run, counted over all its unstable bytes together. |
| `retry_interrupted_update` | boolean | Whether the run puts the interrupted update again after recovery. |
| `preload_before_update` | boolean | Whether the run puts the filler key before the update. |
| `choose_completed_units` | boolean | Whether the run's first choice is the number of units that the torn program completes. |
| `choice_sequence` | array of unsigned 32-bit integers | Choices that the run took, in call order. |
| `event` | string enum | `read_again_by_one_instance`, `read_again_by_a_later_instance`, `programmed_while_unsettled` or `programmed_without_a_read`. |
| `operation_index` | unsigned 64-bit integer | One-based flash operation of the event. |
| `instance` | unsigned 32-bit integer | One-based number of the library instance that made the operation: 1 formats the flash and runs the update until the cut, and each later cold mount takes the next number. |
| `byte_address` | unsigned 64-bit integer | Address of the byte of the torn program. |
| `previous_operation_index` | unsigned 64-bit integer | For a read again, the operation of the byte's last read with unstable bits before it; `0` for a program event. |
| `previous_instance` | unsigned 32-bit integer | For a read again, the instance of that read; `0` for a program event. |
| `call_stack` | array of unsigned 64-bit integers | Return addresses of the call stack at the event, innermost first, each as its offset from the start of the executable's image. |

Every field is required. A byte has unstable bits at a read when its unstable mask is not zero after
the read, and it is unsettled before a program when its unstable or deferred mask is not zero before
the program. The events are:
- `read_again_by_one_instance`: a byte with unstable bits is read again by the instance that read it last;
- `read_again_by_a_later_instance`: a byte with unstable bits that an earlier instance read is read by a later one;
- `programmed_while_unsettled`: a program covers an unsettled byte;
- `programmed_without_a_read`: a program covers a byte that no read has covered since the cut.

An erase stops the watch of the bytes it covers. A program reports `programmed_while_unsettled`
before `programmed_without_a_read` for the same byte. `double_read_scan` writes the records of a run
after the run, in the order of its events.

## Double-read site record

The events of one kind with one call stack over the explored runs of one case.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `double_read_site` | Record discriminator. |
| `library` … `choose_completed_units` | | As in the double-read event record. |
| `event` | string enum | As in the double-read event record. |
| `call_stack` | array of unsigned 64-bit integers | As in the double-read event record. |
| `event_count` | unsigned 64-bit integer | Events of this kind with this call stack in the runs of the case. |
| `run_count` | unsigned 64-bit integer | Runs with one such event at least. |
| `first_run` | unsigned 64-bit integer | One-based number of the first such run in the exploration of the case. |
| `first_choice_sequence` | array of unsigned 32-bit integers | Choices of that run, in call order. |
| `first_operation_index` | unsigned 64-bit integer | Operation of the first such event of that run. |
| `first_instance` | unsigned 32-bit integer | Instance of that event. |
| `first_byte_address` | unsigned 64-bit integer | Byte of that event. |

Every field is required. `event_count` is at least `run_count`, and both are at least 1.

## Double-read run result record

One run of a double-read exploration: its number, whether it was pruned, the oracle rule it violated, and
the site records that hold one of its events. A campaign that writes these records writes one per run, in
the order of the runs, after the double-read site records of the case. A site number is the one-based
position of a site record among the site records of its case, in the order they are written.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `double_read_run_result` | Record discriminator. |
| `library` … `choose_completed_units` | | As in the double-read event record. |
| `run_number` | unsigned 64-bit integer | One-based number of the run in the exploration of the case. |
| `pruned` | boolean | Whether the run stopped at a checkpoint state, as `pruned_run_count` of the explore result record counts it. |
| `violation_rule` | string or `null` | Oracle rule that the run violated, or `null`. A pruned run violates no rule. |
| `site_numbers` | array of unsigned 64-bit integers | Site numbers, in ascending order, of the site records that hold an event of the run. |

Every field is required. Each site number is at least 1, and no site number appears twice.

## Degradation result record

One run of the degradation case at one program operation of the update: the deferred torn-program case in
which every deferred byte of the interrupted unit is unstable, every read before the checkpoint observes one
value, and the checkpoint settles the read unstable bytes, as
[`scan-campaign.md`](scan-campaign.md#running-one-degradation-case) describes.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `degradation_result` | Record discriminator. |
| `library` | string | Adapter identifier, such as `littlefs`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation where the torn program is cut. |
| `read_value` | unsigned 32-bit integer, `0` or `1` | The value that every read of an unstable byte observes before the checkpoint. |
| `retry_interrupted_update` | boolean | Whether the run puts the interrupted update again after recovery. |
| `preload_before_update` | boolean | Whether the run puts the filler key before the update. |
| `completed_unit_count` | unsigned 64-bit integer | Units that the interrupted program completed. |
| `settled_byte_count` | unsigned 64-bit integer | Bytes that the settling at the checkpoint settled; `0` for a run whose first state check failed. |
| `operations_after_checkpoint` | unsigned 64-bit integer | Flash operations after the checkpoint call; `0` for a run that made no checkpoint call. |
| `violation_rule` | string or `null` | Oracle rule that the run violated, or `null`. |
| `details` | string | Details of the run's outcome. |

Every field is required. The run takes no choice from a caller's driver and holds no time, so the record
holds no choice sequence: the same library, geometry, seed, switches, cut and read value give the same
record. A campaign writes one record for each run, in the order of the program operations of the update,
the read value 0 before the read value 1.

## Sample result record

`sample_cuts` writes one `sample_result` record per record of an exploration, for the cut of that record.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `sample_result` | Record discriminator. |
| `library` | string | Adapter identifier, such as `littlefs`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation where the torn program is cut. |
| `model` | string enum | `per-bit` or `per-byte`. |
| `max_value_changes` | unsigned 32-bit integer | Value-change bound of the sampling. Used only by `per-byte`. |
| `sample_count` | unsigned 64-bit integer | Samples drawn for the cut, equal to the `run_count` of its exploration record. |
| `violating_sample_count` | unsigned 64-bit integer | Samples that violated an oracle rule. |
| `first_violation_sample` | unsigned 64-bit integer | One-based number of the first violating sample, or `0`. |
| `violation_rule` | string or `null` | Oracle rule violated by the first violating sample, or `null`. |
| `details` | string | Details of the first violating sample, or `no sample violated an oracle rule`. |
| `choice_sequence` | array of unsigned 32-bit integers | Choices of the first violating sample, in call order; empty when none violated a rule. |

Every field is required. The record holds no times.

## Nested sweep summary record

`scan_run_nested_sweep` writes one `scan_nested_sweep_summary` record per first-level clean cut of the update, after the nested cases of that cut. The nested cases of a cut cut its recovery mount at each of its operations, in order.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `scan_nested_sweep_summary` | Record discriminator. |
| `library` | string | Adapter identifier, such as `flashdb`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation where the first-level clean cut is made. |
| `recovery_operation_count` | unsigned 64-bit integer | Operations of the recovery mount that the cut follows, each of which is a nested cut. |
| `nested_case_count` | unsigned 64-bit integer | Nested cases run for the cut; equal to `recovery_operation_count`. |
| `violation_count` | unsigned 64-bit integer | Nested cases of the cut that violated an oracle rule. |

Every field is required. The record holds no times.

## Nested sweep violation record

`scan_run_nested_sweep` writes one `scan_nested_violation` record per nested case that violated an oracle rule, before the summary record of its first-level cut. The nested cases draw the choice sequence `0,0`, which the record does not hold.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `scan_nested_violation` | Record discriminator. |
| `library` | string | Adapter identifier, such as `flashdb`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation where the first-level clean cut is made. |
| `nested_cut_operation_index` | unsigned 64-bit integer | One-based flash operation of the recovery mount that the nested cut interrupts. |
| `violation_rule` | string | Oracle rule that the nested case violated. |
| `details` | string | Explanation of the violated rule. |

Every field is required. The record holds no times.

## Workload sample result record

`sample_workload_cuts` writes one `workload_sample_result` record per sample of a multi-key workload,
as [`scan-campaign.md`](scan-campaign.md#sampling-cuts-on-a-multi-key-workload) describes.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `workload_sample_result` | Record discriminator. |
| `library` | string | Adapter identifier, such as `flashkv`. |
| `workload_seed` | unsigned 64-bit integer | Seed of the workload and of the samples' drivers. |
| `key_count` | unsigned 32-bit integer | Number of workload key ids. |
| `operation_count` | unsigned 32-bit integer | Number of workload operations. |
| `restart_interval` | unsigned 32-bit integer | Operations between two cold restarts, or `0`. |
| `sample_index` | unsigned 64-bit integer | Zero-based number of the sample. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation of the cut, counted from the first operation after formatting. |
| `fault_model` | string enum | `clean_cut`, `torn_program`, or `torn_erase`. |
| `interrupted_operation` | unsigned 64-bit integer | One-based workload operation that the cut interrupts, or after which the interrupted restart runs. |
| `interrupted_step` | string enum | `get`, `put`, `delete`, or `restart`. |
| `choice_sequence` | array of unsigned 32-bit integers | Choices of the sample in call order, starting with the cut. |
| `violation_rule` | string or `null` | Violated oracle rule, or `null` when no violation occurs. |
| `details` | string | Short explanation of the observed outcome. |

Every field is required. The record holds no times.

## Maintenance result record

One run of the mixed maintenance workload on one library: an uninterrupted run against a reference
model, or a sampled run that takes a power cut; `run_maintenance` writes it, as
[`scan-campaign.md`](scan-campaign.md#running-the-maintenance-workload) describes. The operation
kinds, in the order of the counts, are
`get`, `put`, `delete`, `restart`, `collect`, `snapshot_check`, `transaction_begin`,
`transaction_commit` and `transaction_abort`.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` or `2` | Record schema version: `2` for a record with `preload_key_count`, `1` for a record without it. |
| `record_type` | string, `maintenance_result` | Record discriminator. |
| `library` | string | Adapter identifier, such as `flashkv`. |
| `sector_size_bytes` | unsigned 64-bit integer | Sector size of the flash. |
| `sector_count` | unsigned 64-bit integer | Number of sectors of the flash. |
| `read_unit_bytes` | unsigned 64-bit integer | Read unit of the flash. |
| `program_unit_bytes` | unsigned 64-bit integer | Program unit of the flash. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `key_count` | unsigned 32-bit integer | Number of workload key ids. |
| `operation_count` | unsigned 32-bit integer | Number of workload operations, not counting the preload. |
| `preload_key_count` | unsigned 32-bit integer, present only when above `0` | Keys `0` to this count minus one, put in order before the workload operations. Their puts count in `executed_count` and `refused_put_count`. A record with this field has `schema_version` 2; a run without a preload writes version 1 and no such field, so its bytes are unchanged. |
| `weights` | object of unsigned 32-bit integers | Weight of each operation kind in the mix, one member per kind. |
| `executed_count` | object of unsigned 64-bit integers | Operations of each kind that the uninterrupted run executed. A put or a delete inside a transaction counts as a put or a delete, and an operation that the library refused with `NO_SPACE` counts as executed. |
| `skipped_count` | object of unsigned 64-bit integers | Operations of each kind that the run skipped because the library lacks them: a collect, a snapshot check, a transaction with its begin, its puts and deletes and its ending. |
| `refused_put_count` | unsigned 64-bit integer | Puts, outside or inside a transaction, that the library refused with `NO_SPACE`. |
| `refused_commit_count` | unsigned 64-bit integer | Commits that the library refused with `NO_SPACE`; the run aborts each of them, and that abort is not counted among the aborts. |
| `fault_model` | string enum | `none`, `clean_cut`, `torn_program`, or `torn_erase`. |
| `cut_operation_index` | unsigned 64-bit integer or `null` | One-based flash operation of the cut, counted from the first operation after formatting; `null` for `none`. |
| `interrupted_operation` | unsigned 64-bit integer or `null` | One-based operation that the cut interrupts, numbered with the preload puts first; `null` for `none`. |
| `choice_sequence` | array of unsigned 32-bit integers | Choices of the sampled run in call order; empty for `none`. |
| `violation_rule` | string or `null` | Oracle rule, or `collect_changed_content`, `snapshot_mismatch`, `aborted_transaction_visible` or `recovery_mount_failed` (the first mount after the cut failed), that the run violated, or `store_error_during_check` (a call of the store returned an error status during a check, a result of the library), or `oracle_check_not_run` (the oracle could not run its check because of its arguments or its memory, a failure of the harness that says nothing about the library); `null` when none. A record written before commit `a733d73` can name `oracle_execution_failed`, which covers a store error and a failure of the oracle alike; the analysis counts it as a violation. No later record carries it. |
| `violation_operation` | unsigned 64-bit integer or `null` | One-based operation whose check failed in an uninterrupted run, numbered with the preload puts first; the check of the final state, after the last operation, records the number of the last operation, `preload_key_count` + `operation_count`, although its own check passed. `null` for a sampled run and when no rule was violated. |
| `details` | string | Explanation of the outcome; `no oracle rule was violated` for an uninterrupted run without a violation. |

Every field is required. The record holds no times. The flash fields and the workload fields
name the run, so that a record replays from itself. A sampled run carries the counts of the
uninterrupted run of its configuration, so every sample of one configuration has the same counts.
A sampled campaign whose uninterrupted run violates a rule writes that run's record, with
`fault_model` `none`, and no sample.

Schema version 2 has the row set of version 1, with `preload_key_count` inserted after
`operation_count`. Readers accept versions 1 and 2. No reader of this record type exists in
`analysis/`, `scripts/` or `tests/scripts/` yet; any reader added must accept both versions.

With a preload, the operations are numbered from the first preload put. Operations `1` to
`preload_key_count` are the puts of keys `0` to `preload_key_count` - 1, in key order, and the
workload operations follow from `preload_key_count` + 1. `interrupted_operation` and
`violation_operation` use this numbering. `cut_operation_index` counts the flash operations of the
whole run, the preload included, from the first operation after formatting. `operation_count`
excludes the preload.

## Comparison run record

`run_comparison` writes one `comparison_run` record per seed, as [`comparison.md`](comparison.md#measured-run) describes.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `comparison_run` | Record discriminator. |
| `library` | string | Library name, such as `flashkv`. |
| `workload_seed` | unsigned 64-bit integer | Seed of the workload. |
| `key_count` | unsigned 32-bit integer | Number of workload key ids. |
| `operation_count` | unsigned 32-bit integer | Number of workload operations. |
| `restart_interval` | unsigned 32-bit integer | Operations between two cold restarts, or `0`. |
| `sector_size_bytes` | unsigned 64-bit integer | Sector size of the flash. |
| `sector_count` | unsigned 64-bit integer | Number of sectors of the flash. |
| `program_unit_bytes` | unsigned 64-bit integer | Program unit of the flash. |
| `flash_operation_count` | unsigned 64-bit integer | Flash operations of the workload after formatting. |
| `simulated_time_ns` | unsigned 64-bit integer | Simulated time of the workload. |
| `restart_count` | unsigned 64-bit integer | Restart steps of the run. |
| `refused_put_count` | unsigned 64-bit integer | Puts that the library refused for lack of space. |
| `payload_bytes` | unsigned 64-bit integer | Key and value bytes of the puts that succeeded. |
| `program_bytes` | unsigned 64-bit integer | Bytes programmed by the workload. |
| `erase_count` | unsigned 64-bit integer | Erases of the workload. |
| `write_amplification_milli` | unsigned 64-bit integer or `null` | Program bytes per payload byte, in thousandths; `null` without payload. |
| `erases_per_mib_payload_milli` | unsigned 64-bit integer or `null` | Erases per mebibyte of payload, in thousandths; `null` without payload. |
| `largest_put_work` | object | Largest flash work of one put: `erase_count`, `program_count`, `program_bytes`, `read_count`, `read_bytes`. |
| `largest_restart_work` | object | Largest flash work of one restart, with the same five fields. |
| `latency` | object | Objects `get`, `put`, `delete`, `restart`; each holds `count`, `mean_ns`, `p99_ns` and `worst_ns`. |

Every field is required. The steps are in `comparison_step` records.

## Comparison step record

One `comparison_step` record per step of a run, after the run record.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `comparison_step` | Record discriminator. |
| `library` | string | Library name. |
| `workload_seed` | unsigned 64-bit integer | Seed of the workload. |
| `step_index` | unsigned 64-bit integer | Zero-based position of the step in the run. |
| `kind` | string enum | `get`, `put`, `delete`, or `restart`. |
| `operation_index` | unsigned 64-bit integer | Zero-based workload operation of the step; a restart follows the operation with this index. |
| `status` | integer | Key-value status of the operation, as `enum kv_status` codes it; `0` for a restart. |
| `first_operation` | unsigned 64-bit integer | Flash operations before the step, counted after formatting. |
| `operation_count` | unsigned 64-bit integer | Flash operations of the step. |
| `erase_count` | unsigned 64-bit integer | Erases of the step. |
| `program_count` | unsigned 64-bit integer | Programs of the step. |
| `program_bytes` | unsigned 64-bit integer | Bytes programmed by the step. |
| `read_count` | unsigned 64-bit integer | Reads of the step. |
| `read_bytes` | unsigned 64-bit integer | Bytes read by the step. |
| `simulated_time_ns` | unsigned 64-bit integer | Simulated time of the step. |

Every field is required.

## Comparison recovery record

One `comparison_recovery` record per cut position, from 1 to 16.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `comparison_recovery` | Record discriminator. |
| `library` | string | Library name. |
| `workload_seed` | unsigned 64-bit integer | Seed of the workload. |
| `cut_position` | unsigned 64-bit integer | Cut position, from 1 to 16. |
| `step_index` | unsigned 64-bit integer | Step of the run that the cut interrupts. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation of the cut, counted after formatting. |
| `interrupted_operation_count` | unsigned 64-bit integer | Flash operations that the interrupted step completed before the cut. |
| `interrupted_status` | integer | Key-value status of the interrupted operation. |
| `mount_status` | integer | Scan status of the mount after the power loss; `0` when it succeeded. |
| `probe_status` | integer or `null` | Key-value status of the probe put; `null` when the mount failed and no probe ran. |
| `recovery_operation_count` | unsigned 64-bit integer | Flash operations of the mount. |
| `recovery_erase_count` | unsigned 64-bit integer | Erases of the mount. |
| `recovery_program_count` | unsigned 64-bit integer | Programs of the mount. |
| `recovery_program_bytes` | unsigned 64-bit integer | Bytes programmed by the mount. |
| `recovery_read_count` | unsigned 64-bit integer | Reads of the mount. |
| `recovery_read_bytes` | unsigned 64-bit integer | Bytes read by the mount. |
| `recovery_simulated_time_ns` | unsigned 64-bit integer | Simulated time of the mount. |

Every field is required. The status codes are those of `enum kv_status` and `enum scan_status`.

## Comparison wear record

One `comparison_wear` record per seed, after the run's step records.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `comparison_wear` | Record discriminator. |
| `library` | string | Library name. |
| `workload_seed` | unsigned 64-bit integer | Seed of the workload. |
| `sector_count` | unsigned 64-bit integer | Number of sectors. |
| `endurance_erases` | unsigned 64-bit integer | Erases per sector that the profile allows. |
| `total_erase_count` | unsigned 64-bit integer | Erases of the workload, summed over the sectors. |
| `min_sector_erase_count` | unsigned 64-bit integer | Smallest erase count of one sector in the workload. |
| `max_sector_erase_count` | unsigned 64-bit integer | Largest erase count of one sector in the workload. |
| `lifetime_operations` | unsigned 64-bit integer or `null` | Workload operations until the most worn sector reaches the endurance; `null` when no sector was erased. |

Every field is required.

## Comparison capacity record

One `comparison_capacity` record per library. The capacity does not depend on a seed, so the record has no `workload_seed`.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `comparison_capacity` | Record discriminator. |
| `library` | string | Library name. |
| `key_cap` | unsigned 64-bit integer | Number of keys that the measure tries to store. |
| `keys_stored` | unsigned 64-bit integer | Keys stored before the library refused one. |
| `status_at_stop` | integer | Key-value status of the refusal; `0` when the measure reached `key_cap`. |
| `key_limit` | unsigned 64-bit integer | Key limit that the library declares, or `0` for none. |
| `key_bytes` | unsigned 64-bit integer | Key size of the workload. |
| `value_bytes` | unsigned 64-bit integer | Value size of the workload. |
| `usable_bytes` | unsigned 64-bit integer | Key and value bytes of the stored keys. |

Every field is required.

## Comparison flashkv bound record

One `comparison_flashkv_bound` record per row of the flashkv bound, four per seed for `flashkv`.

Schema version 2 adds `bound_simulated_time_ns`. Version 1 records have no time field, so a reader of
version 2 rejects them.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `2` | Record schema version. |
| `record_type` | string, `comparison_flashkv_bound` | Record discriminator. |
| `library` | string | Library name, `flashkv`. |
| `workload_seed` | unsigned 64-bit integer | Seed of the workload. |
| `operation` | string enum | `write`, `close`, `open`, or `open_any_content`. |
| `observed_run` | boolean | `false` when the adapter does not run the operation kind. |
| `bound_erase_count` | unsigned 64-bit integer | Erases of the engine's worst case of the operation. |
| `bound_program_count` | unsigned 64-bit integer | Programs of the engine's worst case. |
| `bound_program_bytes` | unsigned 64-bit integer | Bytes programmed by the engine's worst case. |
| `bound_read_count` | unsigned 64-bit integer | Reads of the engine's worst case. |
| `bound_read_bytes` | unsigned 64-bit integer | Bytes read by the engine's worst case. |
| `bound_simulated_time_ns` | unsigned 64-bit integer | Simulated time of the bound under the timing of the run: erases times the erase time of a sector, plus programmed bytes times the program time of a byte, plus read bytes times the read time of a byte. |
| `observed_erase_count` | unsigned 64-bit integer or `null` | Largest erases observed for the operation kind; `null` when not run. |
| `observed_program_count` | unsigned 64-bit integer or `null` | Largest programs observed; `null` when not run. |
| `observed_program_bytes` | unsigned 64-bit integer or `null` | Largest bytes programmed observed; `null` when not run. |
| `observed_read_count` | unsigned 64-bit integer or `null` | Largest reads observed; `null` when not run. |
| `observed_read_bytes` | unsigned 64-bit integer or `null` | Largest bytes read observed; `null` when not run. |

Every field is required. Each observed field is the largest value of that field over the operations of the kind, so the fields may come from different operations.

## Comparison recovery progress record

One `comparison_recovery_progress` record per cut position and count of interrupted recoveries,
written by `measure_recovery_progress`: positions 1 to 16 in order, and within each position the
counts 1, 2, 4 and 8. A recovery is a mount after the device is reopened and, when the mount
succeeds, the probe put.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `2` | Record schema version. |
| `record_type` | string, `comparison_recovery_progress` | Record discriminator. |
| `library` | string | Library name. |
| `workload_seed` | unsigned 64-bit integer | Seed of the workload. |
| `cut_position` | unsigned 64-bit integer | Cut position, from 1 to 16. |
| `step_index` | unsigned 64-bit integer | Step of the run that the cut interrupts. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation of the cut, counted after formatting. |
| `interruption_count` | unsigned 64-bit integer | Recoveries to interrupt before the final one: 1, 2, 4 or 8. |
| `cut_kind` | string, `clean` or `torn` | Kind of the cut of the put that the cut position selects: `clean` for a power cut, `torn` for a torn program. |
| `budget_divisor` | unsigned 64-bit integer | Divisor of the reference recovery's flash operations that gives the budget: `2`. |
| `budget_operation_count` | unsigned 64-bit integer | Flash operations after which each interrupted recovery is cut: the reference recovery's divided by `budget_divisor`, rounded up. |
| `interrupted_count` | unsigned 64-bit integer | Recoveries that the power cut; fewer than `interruption_count` when one finished within the budget. |
| `finished_within_budget` | boolean | Whether a recovery finished before its cut; that recovery is then the final one. |
| `mount_status` | integer | Scan status of the final recovery's mount; `0` when it succeeded. |
| `probe_status` | integer or `null` | Key-value status of the final recovery's probe put; `null` when its mount failed. |
| `reference_work` | object | Work of a recovery of the same cut that nothing interrupts, with the fields below. |
| `interrupted_work` | object | Summed work of the interrupted recoveries, with the fields below. |
| `interrupted_works` | array of objects | Work of each interrupted recovery, in the order they ran: `interrupted_count` objects, each with the fields below. |
| `final_work` | object | Work of the final recovery, with the fields below. |

Each work object holds:

| Field | Type | Meaning |
|---|---|---|
| `operation_count` | unsigned 64-bit integer | Flash operations. |
| `erase_count` | unsigned 64-bit integer | Erases. |
| `program_count` | unsigned 64-bit integer | Programs. |
| `program_bytes` | unsigned 64-bit integer | Bytes programmed. |
| `read_count` | unsigned 64-bit integer | Reads. |
| `read_bytes` | unsigned 64-bit integer | Bytes read. |
| `simulated_time_ns` | unsigned 64-bit integer | Simulated time. |

Every field is required. The status codes are those of `enum kv_status` and `enum scan_status`.

Version 1 records have no `cut_kind` and no `interrupted_works`. A reader takes their cut as `clean` and treats the work of each interrupted recovery as not measured; it does not infer that work from `interrupted_work`.

## Comparison progress oracle record

One `comparison_progress_oracle` record after each `comparison_recovery_progress` record, with the
same cut position and count, written by `measure_recovery_progress`. The check reads every key of
the workload through the store after the final recovery, and compares the store with the state
before the cut and the state after it.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `comparison_progress_oracle` | Record discriminator. |
| `library` | string | Library name. |
| `workload_seed` | unsigned 64-bit integer | Seed of the workload. |
| `cut_position` | unsigned 64-bit integer | Cut position, from 1 to 16. |
| `interruption_count` | unsigned 64-bit integer | Recoveries to interrupt before the final one: 1, 2, 4 or 8. |
| `cut_kind` | string, `clean` or `torn` | Kind of the cut of the put: `clean` for a power cut, `torn` for a torn program. |
| `checked` | boolean | Whether the check ran; `false` when the final recovery's mount failed. |
| `rule` | string | The rule that the store broke: `cut_partial_value` when some workload key holds neither its value before the cut nor its value after it (the check compares every key of the store with both states, not only the cut key); `store_error_during_check` when a store read failed during the check; `none` when the check found no violation or did not run. |
| `store_status` | integer | Key-value status of the read that decided the outcome: the observed status of the read that the check judged a violation or a failure; `0` when the check found no violation. |
| `keys_checked` | unsigned 64-bit integer | Workload keys that the check read, including a key whose read failed; `0` when it did not run. |

Every field is required. The status code is that of `enum kv_status`.

## Comparison endurance record

One `comparison_endurance` record per run of `comparison_measure_endurance`: one library, one seed,
one mix of operations and one endurance. The run has no power cuts; the endurance is a parameter of
the run that sets the erases per sector at which a sector wears out, not a property of a chip.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `comparison_endurance` | Record discriminator. |
| `library` | string | Library name. |
| `workload_seed` | unsigned 64-bit integer | Seed of the workload and of the end-of-life draws. |
| `key_count` | unsigned 64-bit integer | Keys of the workload. |
| `weights` | object | Weights of the mix of operations, with the fields below. |
| `sector_count` | unsigned 64-bit integer | Number of sectors. |
| `endurance_erases` | unsigned 64-bit integer | Erases per sector at which a sector wears out in this run. |
| `operation_cap` | unsigned 64-bit integer | Operations of the workload. |
| `operations_run` | unsigned 64-bit integer | Operations that ran. |
| `stop_reason` | string | Why the run ended: `operation_cap`, `mount_failed` (a restart did not mount) or `unusable` (consecutive operations answered with an I/O error). |
| `failed_flash_operation_count` | unsigned 64-bit integer | Flash operations that the device failed over the run. |
| `refused_put_count` | unsigned 64-bit integer | Puts that the library refused for lack of space. |
| `first_failed_flash_operation` | object or `null` | The first flash operation that the device failed; `null` when none failed. |
| `first_user_visible_error` | object or `null` | The first workload operation, or read after a restart, that the library answered with a status the workload does not accept; `null` when none. |
| `first_lost_acknowledgement` | object or `null` | The first answer that the model of the keys cannot explain; `null` when none. |
| `stop` | object | The end of the run. |

The `weights` object holds:

| Field | Type | Meaning |
|---|---|---|
| `get` | unsigned 64-bit integer | Weight of gets. |
| `put` | unsigned 64-bit integer | Weight of puts. |
| `delete` | unsigned 64-bit integer | Weight of deletes. |

Each event object holds:

| Field | Type | Meaning |
|---|---|---|
| `operation_index` | unsigned 64-bit integer | Zero-based workload operation during or after which the event happened. |
| `payload_bytes` | unsigned 64-bit integer | Key and value bytes of the puts that succeeded up to the end of that operation. |
| `sector_erase_counts` | array of unsigned 64-bit integers | Erase count of every sector at that moment, `sector_count` entries. |

Every field is required. Only the first occurrence of each event is recorded.

## Footprint result record

`scripts/footprint/footprint_record.py` writes one `footprint_result` record per library, as
[`library-footprint.md`](library-footprint.md) describes. The records are JSON Lines written by that script, not by the
`jsonl` builder. The fields follow in this order.

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `footprint_result` | Record discriminator. |
| `library` | string | One of `littlefs`, `flashdb`, `spiffs`, `flashkv`, `zephyr_nvs`, `zms`, `esp_idf_nvs`. |
| `status` | string enum | `measured`, or `not_measured` when the library's sources do not build. |
| `reason` | string or `null` | The first compiler error of a `not_measured` library, otherwise `null`. |
| `caller_buffer_bytes` | unsigned integer | Caller buffers of one operation: `WL_KEY_BYTES + 2 * WL_VALUE_BYTES`. A configuration value, set also in a `not_measured` record. |
| `rom_text_bytes` | unsigned integer or `null` | `.text` of the library and its port. |
| `rom_rodata_bytes` | unsigned integer or `null` | Read-only data of the library and its port. |
| `rom_data_bytes` | unsigned integer or `null` | Initial data of the library and its port, stored in the flash image. |
| `rom_bytes` | unsigned integer or `null` | Sum of the three ROM fields above. |
| `ram_data_bytes` | unsigned integer or `null` | `.data` of the library and its port in RAM. |
| `ram_bss_bytes` | unsigned integer or `null` | `.bss` of the library and its port. |
| `heap_peak_bytes` | unsigned integer or `null` | Largest sum of requested bytes of live blocks; `null` in the static record. |
| `heap_peak_allocations` | unsigned integer or `null` | Largest number of live blocks; `null` in the static record. |
| `stack_bytes` | unsigned integer or `null` | Deepest operation stack plus deepest port callback stack, an upper bound. |
| `ram_bytes` | unsigned integer or `null` | Data, bss, caller buffers, heap peak and stack; `null` until the heap peak is known. |

Every measured field is `null` in a `not_measured` record. The records hold no times.
