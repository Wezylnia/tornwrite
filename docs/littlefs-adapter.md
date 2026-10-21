# LittleFS KV Adapter

The adapter connects LittleFS v2.11.3 to the simulator block callbacks and exposes the common KV
interface. The upstream source is pinned as a Git submodule; its release and license are recorded in
[`third-party.md`](third-party.md).

## Geometry and storage

The LittleFS block size must match the simulator sector size. The configured block count cannot
exceed the device sector count. Read and program units must be multiples of the corresponding
simulator units, divide the block size, and fit the 256-byte LittleFS cache. The adapter uses a
16-byte lookahead buffer and a block-cycle setting of 100.

Binary keys are encoded as lowercase hexadecimal filenames. A key can contain 1–15 bytes: the
prefix plus two hexadecimal characters per byte must fit LittleFS's configured 31-character name
limit. A value holds 1 to 256 bytes (`LFS_KV_MAX_VALUE_BYTES`); `get` reads it into a fixed
buffer of the adapter and copies it to the caller only when the read and the close succeed, so the
adapter allocates nothing. A value update writes a staging file, closes it, and renames it to the
key's path.
The adapter maps LittleFS callback failures to `KV_STATUS_IO_ERROR` and maps missing files, space
exhaustion, and allocation errors to the matching KV statuses.

The simulator's `sync` callback succeeds because simulator writes take effect immediately in host
memory. It does not model a separate controller cache or a hardware flush command.

## Recovery and choices

After a simulated interruption, `reopen` unmounts LittleFS, reopens the device if needed, and mounts
the same flash image again. An optional caller-owned choice driver, attached to the flash device
with `fsim_device_set_choice_driver`, supplies decisions for writes to weak sectors and observations
of unstable bits. The driver must remain valid while attached to the device.

## Scan target

`littlefs_scan_target` (in `adapters/littlefs/src/scan_target.c`) names the target `littlefs`. It
supports a geometry with at least two sectors whose read and program units divide the sector size,
and builds the LittleFS geometry from it: one block per sector, the read unit as `read_size` and the
program unit as `prog_size`. The adapter itself then refuses units that do not fit its cache. The
campaigns run with `build/gcc/tools/run_scan littlefs <geometry> <output.jsonl> <seed>`, for
example in `8x256-prog16` or `16x4096-prog1`.

## Tests

`tests/adapters/littlefs/test_littlefs_kv.c` checks format and mount, CRUD across remount, buffer
preservation on errors, key-length limits, geometry mismatch, weak-sector choices, and 10,000 seeded
operations against the reference model. `tests/harness/scan/test_scan.c` checks the scan campaign's
JSONL records, fault-model coverage, zero oracle violations, and byte-for-byte determinism for a
fixed seed.
