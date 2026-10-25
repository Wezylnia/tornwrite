# Record Schema

## Encoding

Records use UTF-8 JSON Lines: one JSON object per line, terminated by LF. Field order is the order listed below. Numbers are non-negative decimal JSON integers unless stated otherwise. Strings use standard JSON escaping. A schema change that adds, removes, renames, or changes a field increments `schema_version`; readers reject unsupported versions.

The record writers use the `jsonl` builder. It validates every text field as UTF-8, escapes JSON quotes, backslashes, and control bytes, and rejects a value placed where JSON does not allow it. A record is written only when it is complete, and invalid input writes no bytes. Each successful write appends one LF-terminated record; the caller owns and flushes the stream. `flashsim` writes `flash_operation` and `trace_replay_result` records, `scan` writes `scan_result` records, and `explore` writes `explore_result` records. Booleans are the JSON literals `true` and `false`.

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

`replay_scan` with the word `trace` writes the flash operations of the replayed case as `flash_operation` records, in the order they ran, to the file that the word names. An operation that a power cut interrupted, a clean cut after it, a torn program or a torn erase, returned the power-cut status, so its record has the `result` `-10`. An operation that a worn sector failed returned the operation-failed status, so its record has the `result` `-14`. Every other record has the `result` `0`. A clean cut before an operation stops it from running, so that operation has no record and the next operation takes its index.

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

Every field is required. A successful run uses an empty `choice_sequence` only when the selected model makes no choices. Timestamps, machine-local paths, and plan-tracking fields are not part of schema v1.

`shrink_choices` writes one record of this type for the shortened case, with the shortened `choice_sequence` and the `violation_rule` and `details` of the replay of that sequence; its `record_type` follows the words `retry` and `preload` as a campaign's does.

A retry campaign writes the same fields, in the same order, with `record_type` `scan_retry_result`. Its
checks are described in [`scan-campaign.md`](scan-campaign.md#retrying-the-interrupted-update).

A preloaded campaign writes the same fields with `record_type` `scan_preload_result`, and with the retry
`scan_preload_retry_result`. Its filler puts are described in
[`scan-campaign.md`](scan-campaign.md#preloading-the-update).

A campaign writes its records in this order: the clean-cut, torn-program and torn-erase cases of each operation of the update, then the weak-sector case, then the nested recovery case. In schema v1 the nested recovery record has `fault_model` `clean_cut`; its `cut_operation_index` is the first flash operation of the recovery mount, where the second cut is armed, and its `choice_sequence` holds the phase of the update's cut and the phase of the recovery cut. It is recognised by its place, the last record of a campaign. `replay_scan` given its fields runs a plain clean cut, which is a different case.

## Explore result record

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | integer, `1` | Record schema version. |
| `record_type` | string, `explore_result` | Record discriminator. |
| `library` | string | Adapter identifier, such as `littlefs`. |
| `workload_seed` | unsigned 64-bit integer | Seed used to generate the workload. |
| `cut_operation_index` | unsigned 64-bit integer | One-based flash operation where the torn program is cut. |
| `max_value_changes` | unsigned 32-bit integer | Value changes that the device may make over a run, counted over all its unstable bytes together. |
| `max_runs_per_case` | unsigned 64-bit integer | Runs that the case may make before it stops. |
| `state_pruning` | boolean | Whether a run that reaches a checkpoint state an earlier run reached, with other choices before the checkpoint, stops there. |
| `run_count` | unsigned 64-bit integer | Runs made for the case. |
| `pruned_run_count` | unsigned 64-bit integer | Runs stopped at a checkpoint state an earlier run reached with other choices before the checkpoint. |
| `state_count` | unsigned 64-bit integer | Distinct checkpoint states reached by the case. |
| `violating_run_count` | unsigned 64-bit integer | Runs that violated an oracle rule. |
| `first_violation_run` | unsigned 64-bit integer | One-based number of the first violating run, or `0` when no run violated a rule. |
| `complete` | boolean | `true` when the exploration ended before the run limit. With pruning on, every continuation of every checkpoint state that a run reached first has been run. |
| `violation_rule` | string or `null` | Oracle rule violated by the first violating run, or `null`. |
| `details` | string | Details of the first violating run, or `no explored run violated an oracle rule`. |
| `choice_sequence` | array of unsigned 32-bit integers | Choices of the first violating run, in call order; empty when no run violated a rule. |

Every field is required. A campaign writes one record for each program operation of the update, in the order of those operations. The record holds no times.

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
