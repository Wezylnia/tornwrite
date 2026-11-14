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
adapter allocates nothing. A value update in the default put mode, `LFS_KV_PUT_STAGED`, writes a staging file, closes it, and
renames it to the key's path. The put mode `LFS_KV_PUT_IN_PLACE` truncates the key's file and writes
the value into it, with no staging file and no rename, so a power cut between the two steps can leave
the key with a shorter or empty value. The put mode `LFS_KV_PUT_CROSS_PAIR` keeps the keys in the
directory `values`, which the format creates, and renames the staging file from the root into it, so
the rename crosses two metadata pairs and commits twice: the commit in `values` adds the entry, and
the commit in the root deletes the staging entry. Between the two commits the medium holds a pending
move in the library's global state. The layout puts a follower behind the moved entry: the staging
entry `t<key>` sorts before `values` in the root, so the pending move names the entry that precedes
`values`, and `lfs_dir_getslice` hides the entry that follows it (littlefs#1227, which hides the
follower whatever its kind). While the pending move is on the medium, every key reads as absent. A
put on a volume that has no `values` returns `KV_STATUS_NOT_FOUND`, and `lfs_kv_mount` does not
create the directory. The put mode is chosen when the adapter is created with
`lfs_kv_create_with_put_mode` and does not change afterwards.
The adapter reports a program or an erase that the flash fails (`FSIM_STATUS_OPERATION_FAILED`, a
worn sector) to LittleFS as `LFS_ERR_CORRUPT`, the library's bad block, and any other failure of a
flash callback as `LFS_ERR_IO`, which the store reports as `KV_STATUS_IO_ERROR`. A bad block makes
the library write the data to another block, except in the root pair, which it cannot move: the
library then answers `LFS_ERR_NOSPC`, reported as `KV_STATUS_NO_SPACE`, and the store keeps its
content readable. The adapter maps missing files, space exhaustion, and allocation errors to the
matching KV statuses. A removal that the library cannot record on a full store is `LFS_ERR_NOSPC` too,
reported as `KV_STATUS_NO_SPACE`, and the key stays.

The simulator's `sync` callback succeeds because simulator writes take effect immediately in host
memory. It does not model a separate controller cache or a hardware flush command.

## Recovery and choices

After a simulated interruption, `reopen` unmounts LittleFS, reopens the device if needed, and mounts
the same flash image again. An optional caller-owned choice driver, attached to the flash device
with `fsim_device_set_choice_driver`, supplies decisions for writes to weak sectors and observations
of unstable bits. The driver must remain valid while attached to the device.

## Collection

The store's maintenance table has one member, `collect`, which calls `lfs_fs_gc`. The library
restores consistency (the pending move or orphan work of an interrupted commit), compacts each
metadata pair that is not erased or whose commits reach past its threshold, and fills the allocator's
lookahead. The adapter leaves `compact_thresh` at zero, so the threshold is the library's default of
`block_size - block_size / 8` bytes. A compaction erases the block of the pair that is not active and
writes the live content there; a store below the threshold changes no byte. The collection changes no
key or value. On a full store that the library cannot compact, it answers `LFS_ERR_NOSPC`, reported
as `KV_STATUS_NO_SPACE`, and the content stays as it was. It has no transaction or snapshot members.

## Scan target

`littlefs_scan_target` (in `adapters/littlefs/src/scan_target.c`) names the target `littlefs`. It
supports a geometry with at least two sectors whose read and program units divide the sector size,
and builds the LittleFS geometry from it: one block per sector, the read unit as `read_size` and the
program unit as `prog_size`. The adapter itself then refuses units that do not fit its cache. The
campaigns run with `build/gcc/tools/run_scan littlefs <geometry> <output.jsonl> <seed>`, for
example in `8x256-prog16` or `16x4096-prog1`, or on `4x16384-prog1` and `7x131072-prog1`, the layouts
of the STM32F407 boards.

`littlefs_in_place_scan_target` names the target `littlefs_in_place`. It has the same geometry and
callbacks as `littlefs`, but its adapter runs in the in-place put mode. The tools select the target
by that name.

`littlefs_cross_pair_scan_target` names the target `littlefs_cross_pair`. Its adapter runs in the
cross-pair put mode, and it accepts the geometries of `littlefs` that have at least four sectors:
the root pair takes two and the pair of `values` two more. On 16 sectors of 4096 bytes with 16-byte
read and program units and the workload seed `0x20261018`, its campaign has 254 records and 27
violations, all of the rule `cut_partial_value`: 26 clean cuts and the torn program of the root
commit that ends the rename. The `littlefs` target has no violation on the same campaign.

## Recorded cut at operation 193

The recorded torn program of seed `0x2026102F` (8x256-prog16, operation 193) completes 8 units and
leaves bits 20, 25 and 29 of the CRC word of the commit at offset 122 unstable. The word is at
offsets 126 to 129, and its unstable mask is `00 00 10 22`: a draw of 0 reads the word as
`45 2b ef dd`, a draw of 1 as `45 2b ff ff`. The put's two commits follow the commit at 122 in block
0. The fetch that reads bit 25 as 1 rejects the commit at 122 (`third_party/littlefs/lfs.c` line
1208), falls back to the view of block 1 (lines 1146 to 1183), and so drops the two commits of the
put. The compaction then writes block 0 from that view, the put returns OK, and the read-back finds
nothing: `lfs_dir_getslice` returns `LFS_ERR_NOENT` (line 783).

## Tests

`tests/adapters/littlefs/test_littlefs_collect.c` checks the collection: no byte changes on a fresh
store or below the threshold, the single erase and the 122-byte compacted root block past it, the
cut that returns `IO_ERROR`, and the NULL adapter.
`tests/adapters/littlefs/test_littlefs_worn_blocks.c` checks the worn blocks: a failed erase and a
failed program of the block of a value move the value to the next block, and a failed erase of the
root pair leaves `NO_SPACE` with the first value readable.
`tests/adapters/littlefs/test_littlefs_kv.c` checks format and mount, CRUD across remount, buffer
preservation on errors, key-length limits, geometry mismatch, weak-sector choices, 10,000 seeded
operations against the reference model with 16-byte units, and again with one-byte reads and 4-byte
program units (the geometry `16x4096-prog4` of the scan tools), both put modes (the in-place put writes the key's file with
no staging file, the staged put leaves its staging name in flash, and a put mode outside the
enumeration is refused), and the put of the in-place scan target.
`tests/adapters/littlefs/test_littlefs_cross_pair.c` checks the cross-pair put mode: the format
creates `values`, the key's file is in `values` and not in the root, replace, remove, the key-length
limits, a mount that creates nothing, the `NOT_FOUND` of a put on a volume without `values`, and the
put of the cross-pair scan target. `tests/adapters/littlefs/test_littlefs_cross_pair_scan.c` checks
the cross-pair campaign: the four programs of the update, the cut-by-cut outcome of its clean cuts
(the pending move after the first commit of the rename until the second), the torn program of the
second commit, the four-sector minimum, and the staged target's campaign without a violation beside
it. `tests/harness/scan/test_scan.c` checks the scan campaign's
JSONL records, fault-model coverage, zero oracle violations, and byte-for-byte determinism for a
fixed seed. `tests/regressions/littlefs/test_littlefs_recorded_cuts.c` replays the recorded cut of
seed `0x2026102F`, pins its CRC word and unstable mask, the probe put and the read-back, and a
neighbour in which the three bits are programmed.
