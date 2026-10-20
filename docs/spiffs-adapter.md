# SPIFFS Adapter

The adapter runs the SPIFFS 0.3.7 file system as a key-value store on a simulated NOR flash
(`flashsim`) and exposes it through the common `kvapi` interface. Each key is one file. The library
sources are the pinned submodule in `third_party/spiffs`; the adapter contains the configuration,
the flash callbacks and the glue.

## Flash layout

The adapter supports one layout: 16 sectors of 4096 bytes, programmed one byte at a time. Any other
geometry is rejected with `SPIFFS_KV_STATUS_INVALID_ARGUMENT`. The constants
`SPIFFS_KV_SECTOR_SIZE_BYTES`, `SPIFFS_KV_SECTOR_COUNT` and `SPIFFS_KV_PROGRAM_UNIT_BYTES` in
`adapters/spiffs/include/spiffs_kv/spiffs_kv.h` define it.

The library configuration is in `adapters/spiffs/config/spiffs_config.h`. It sets the physical size,
the erase block of 4096 bytes and the logical page of 256 bytes. It also defines the exact-width
types the library expects, turns caching off so each write reaches the flash before the call returns,
and enables the magic word check, so a device without a file system is refused at mount.

## Device binding

The library passes the file system it operates on to every flash callback. The adapter stores itself
in that file system's user data (`spiffs.user_data`), so each callback reaches the flash of its own
adapter. Adapters on different devices run at the same time, and no state is shared between them.
The only call that passes no file system is `SPIFFS_probe_fs`, which the adapter does not use.

## Operations

| Operation | Behaviour |
|---|---|
| `spiffs_kv_format` | Erases every sector, then creates an empty file system. |
| `spiffs_kv_mount` | Mounts the file system already stored on the flash. An unformatted device returns `LIBRARY_ERROR`. |
| `put` | Opens the key's file with create, truncate and write-only flags, writes the value and closes the file. |
| `get` | Returns `NOT_FOUND` for an absent key and `BUFFER_TOO_SMALL` without changing the output when the value does not fit. |
| `remove` | Deletes the key's file; `NOT_FOUND` for an absent key. |
| `sync` | Returns OK. Each file is closed after its write, so nothing is pending. |
| `reopen` | Unmounts, reopens the flash if a power cut interrupted it, and mounts the file system again. |

Keys are stored as file names: `/` followed by the lowercase hexadecimal form of the key. A key of 1
to 16 bytes gives a name of at most 33 characters, within the library's 40-character name limit.
Empty keys are rejected.

## Put is not atomic under a power cut

`put` opens an existing file with `SPIFFS_O_TRUNC`. `SPIFFS_open` then calls `spiffs_object_truncate`,
which deletes the file's data before the new value is written (`third_party/spiffs/src/spiffs_hydrogen.c`).
A power cut between the deletion and the end of the write leaves the key with no complete value.

SPIFFS 0.3.7 offers no replacement that avoids this window with its own primitives. `SPIFFS_rename`
fails with `SPIFFS_ERR_CONFLICTING_NAME` when the destination exists, so a new file cannot take
the place of the old one in one step. The adapter therefore does not provide the all-or-nothing
update that the key-value contract requires, and the scan reports it.

Under a power cut in the window, the scan observes two outcomes:

- the recovered store holds a value that matches neither the old nor the new complete value
  (`cut_partial_value`);
- a read finds the file's size in its header but its data pages deleted, so the oracle cannot compare
  the recovered state (`oracle_execution_failed`, with `SPIFFS_ERR_DELETED` from the read).

For the seed `0x20261018` the campaign records 55 cases and 34 violations: 20 `cut_partial_value` and
14 `oracle_execution_failed`. `tests/adapters/spiffs/test_spiffs_scan.c` characterizes these counts. A
change to `put` or to the flash model changes them and must update that test on purpose.

This is a limitation of the adapter's design with the library's primitives, not a claim about a
defect in the library. Closing it needs a different storage scheme in the adapter, for example
versioned files with a checksum in each value, and that is a design decision outside this adapter.

## Scan target

`spiffs_scan_target` (in `adapters/spiffs/src/scan_target.c`) names the target `spiffs`. It supports
only the layout above. The campaign for the common geometry is run with
`build/gcc/tools/run_scan spiffs 16x4096-prog1 <output.jsonl> <seed>`.

## Tests

- `tests/adapters/spiffs/test_spiffs_kv.c`: round trips, reopen, deletes, mounting an existing image,
  mounting an unformatted device, geometry and key limits, the single-adapter rule, and 10,000 seeded
  operations compared with the reference model after every step.
- `tests/adapters/spiffs/test_spiffs_scan.c`: the target name and layout, and the campaign for the
  seed 0x20261018, with the counts above.
