# FlashDB Adapter

The adapter runs the FlashDB 2.2.0 key-value database in FAL mode on a simulated NOR flash
(`flashsim`) and exposes it through the common `kvapi` interface. The library sources are the pinned
submodule in `third_party/flashdb`; the adapter contains only configuration and glue.

## Flash layout

The adapter supports one layout: 16 sectors of 4096 bytes, programmed one byte at a time. Any other
geometry is rejected with `FLASHDB_KV_STATUS_INVALID_ARGUMENT`. The layout is defined in
`adapters/flashdb/config/fal_cfg.h` and read by both the Flash Abstraction Layer and the adapter.

The layout satisfies the library's requirements, which are read from the submodule source:

- The database sector size equals the device block size and is a power of two
  (`src/fdb.c`, database initialization).
- The total size is a multiple of the sector size and holds at least two sectors (`src/fdb.c`).
- The write granularity is one bit, `FDB_WRITE_GRAN 1`, which is the value for NOR flash.

## Partition table and device binding

The partition table is compiled in (`FAL_PART_HAS_TABLE_CFG`), with one partition named `kvdb` that
covers the whole device. The Flash Abstraction Layer therefore never searches the flash for a
partition table, and no flash operation is spent on that search.

The Flash Abstraction Layer calls its device operations without a context pointer. The adapter binds
the single live adapter to these operations, so only one adapter may exist at a time. A second
`flashdb_kv_create` while one is alive returns `FLASHDB_KV_STATUS_BUSY`.

## Operations

| Operation | Behaviour |
|---|---|
| `flashdb_kv_format` | Erases every sector, then creates an empty database. |
| `flashdb_kv_mount` | Opens the database already stored on the flash. |
| `put` | Stores a value of 1 or more bytes under a key of 1 to 16 bytes. |
| `get` | Returns `NOT_FOUND` for an absent key, `BUFFER_TOO_SMALL` without changing the output when the value does not fit. |
| `remove` | Deletes a present key; `NOT_FOUND` for an absent key. |
| `sync` | Returns OK. The library writes each change before the call returns. |
| `reopen` | Drops the library state, reopens the flash if a power cut interrupted it, and opens the database again. |

Keys are stored as lowercase hexadecimal names, so each key byte uses two characters of the library's
name limit. Values of zero length are rejected by the adapter.

## Scan target

`flashdb_scan_target` (in `adapters/flashdb/src/scan_target.c`) names the target `flashdb`. It
supports only the layout above. The campaign for the common geometry is run with
`build/gcc/tools/run_scan flashdb 16x4096-prog1 <output.jsonl> <seed>`.

## Known candidate

With the seeds `0x20261018` and `0x20261020`, one torn program during an update of an existing key leaves
a recovered value that matches neither the old nor the new complete state (`cut_partial_value`). The
update was never acknowledged. The recorded choice sequences replay to that outcome with `replay_scan`,
and `tests/regressions/flashdb/test_flashdb_recorded_cuts.c` pins them. In both records one choice is
unstable; replacing it with 0 or 1 changes the outcome or runs the replay out of choices.

An earlier characterization ran the update, cut it, and then called the store's `reopen`; it observed
the key missing after recovery. The scan recovers with a cold restart and does not call `reopen`. The
two observations are not yet explained, and the difference is open.

The library's update path first marks the old record as pre-deleted, then writes the new record, then
completes the deletion (`set_kv` in `third_party/flashdb/src/fdb_kvdb.c`). The fault model allows an
unstable value in the interrupted program, and the sources cited in `docs/fault-model.md` describe such
bits. The root cause in the library is not established yet, so the outcome is a candidate and not a
confirmed library defect.

## Tests

- `tests/adapters/flashdb/test_flashdb_kv.c`: round trips, reopen, deletes, mounting an existing image,
  geometry and key limits, the single-adapter rule, and 10,000 seeded operations compared with the
  reference model after every step.
- `tests/adapters/flashdb/test_flashdb_scan.c`: the target name and layout, and the campaign for the
  seed 0x20261018, which must report only the candidate.
- `tests/regressions/flashdb/test_flashdb_recorded_cuts.c`: the two recorded torn-program sequences,
  replayed with `scan_replay_case`, with the rule and details of the recorded outcome.
