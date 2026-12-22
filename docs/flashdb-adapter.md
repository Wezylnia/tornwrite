# FlashDB Adapter

The adapter runs the FlashDB 2.2.0 key-value database in FAL mode on a simulated NOR flash
(`flashsim`) and exposes it through the common `kvapi` interface. The library sources are the pinned
submodule in `third_party/flashdb`; the adapter contains only configuration and glue.

## Flash layout

The adapter supports three layouts, each programmed in the program unit of its build: one byte in the
default build, and four bytes in the build with `FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS=32`:
`flashdb_kv_supports_geometry` takes 16 sectors of 4096 bytes, and the layouts of the two STM32F407
boards, 4 sectors of 16,384 bytes and 7 sectors of 131,072 bytes. Any other geometry is rejected with
`FLASHDB_KV_STATUS_INVALID_ARGUMENT`. The 256-byte sectors of `8x256-prog16` are refused, because the
database sector must be a multiple of the 4096-byte block (the first requirement below).

The layouts satisfy the library's requirements, which are read from the submodule source:

- The database sector size is a power of two and a multiple of the device block size (`src/fdb.c`,
  database initialization). The adapter sets it to the sector of the device with
  `FDB_KVDB_CTRL_SET_SEC_SIZE` before each initialization, and the block is 4096 bytes.
- The total size is a multiple of the sector size and holds at least two sectors (`src/fdb.c`).
- The write granularity is set by the build: one bit, `FDB_WRITE_GRAN 1`, which is the default and the
  value for NOR flash, or 32 bits, a four-byte word (`FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS=32`,
  passed to `FLASHDB_KV_WRITE_GRAN_BITS` in `adapters/flashdb/config/fdb_cfg.h`). The
  library's STM32F4 sample port uses 8 bits (`docs/configuration.md`); one bit is also valid on the
  STM32F407, whose writes change bits from 1 to 0 without an erase, so the STM32F407 layouts differ
  from the 4096-byte one only in their sectors.
- The Flash Abstraction Layer's `write_gran` field (`third_party/flashdb/port/fal/inc/fal_def.h`) is
  set to the same value, but the library does not read it: no file in `third_party/flashdb/src` or
  `third_party/flashdb/port/fal/src` reads it. The granularity that decides the record layout is
  `FDB_WRITE_GRAN`, through `FDB_WG_ALIGN` in `third_party/flashdb/inc/fdb_low_lvl.h`.

## Partition table and device binding

The partition table is compiled in (`FAL_PART_HAS_TABLE_CFG`), so the Flash Abstraction Layer never
searches the flash for a partition table, and no flash operation is spent on that search. In FAL mode
the library takes the size of a database from its partition (`src/fdb.c`), and the Flash Abstraction
Layer reads the table once per process, so the table holds one partition per database size, each at
the start of the device: `kvdb`, 65,536 bytes, for the 4096-byte and 16,384-byte layouts, and
`kvdb_896k`, 917,504 bytes, for the 131,072-byte layout. The flash device spans the largest
partition; the adapter's erase bounds are those of the bound device.

`flashdb_kv_create` names the partition by the length of the bound device, its sector size times its
sector count. It initializes the Flash Abstraction Layer, reads the lengths from the table, and takes
the partition whose length equals that size. A device whose size matches no partition is refused with
`FLASHDB_KV_STATUS_INVALID_ARGUMENT`. `flashdb_kv_supports_geometry` still decides which layouts are
taken. Each of those layouts has the length of one partition, so no supported layout reaches that
refusal.

The Flash Abstraction Layer calls its device operations without a context pointer. The adapter binds
the single live adapter to these operations, so only one adapter may exist at a time. A second
`flashdb_kv_create` while one is alive returns `FLASHDB_KV_STATUS_BUSY`.

`flashdb_kv_suspend` releases the binding and keeps the suspended adapter whole: its library state,
its database and its device stay as they are, so the warm instance is kept while the binding serves
another adapter, such as the cold device of a nested sweep. `flashdb_kv_resume` binds it again, and
returns `BUSY` while another adapter holds the binding. The store of a suspended adapter fails its
calls, because the library's flash operations find no bound device.

## Operations

| Operation | Behaviour |
|---|---|
| `flashdb_kv_format` | Erases every sector, then creates an empty database. |
| `flashdb_kv_mount` | Opens the database already stored on the flash. |
| `put` | Stores a value of 1 or more bytes under a key of 1 to 16 bytes. Returns `IO_ERROR` for a put that ends while a power cut has interrupted the device, whatever the library reports. Otherwise returns `NO_SPACE` when the library reports a full store. |
| `get` | Makes one library lookup, then copies the value from the address that the lookup found. Returns `NOT_FOUND` for an absent key, `BUFFER_TOO_SMALL` without changing the output when the value does not fit, and `IO_ERROR` when the library reports the key as found but its record does not check: the library then sets neither the length nor the address of the value. |
| `remove` | Deletes a present key; `NOT_FOUND` for an absent key. |
| `sync` | Returns OK. The library writes each change before the call returns. |
| `reopen` | Drops the library state, reopens the flash if a power cut interrupted it, and opens the database again. |

Keys are stored as lowercase hexadecimal names, so each key byte uses two characters of the library's
name limit. Values of zero length are rejected by the adapter.

The library reads a value twice in every get. Its lookup (`fdb_kv_get_obj`, which calls `read_kv` in
`src/fdb_kvdb.c`) computes the record's CRC32 over the name and the value in 32-byte pieces and keeps
none of those bytes. The value is then copied with `fdb_blob_read`, which reads it from flash again.
No call of the library's interface returns the bytes that the CRC32 check read, so the adapter cannot
avoid this second read. Under the fault model, where an unstable bit takes a new value at each read,
the copied bytes can differ from the bytes that passed the check. This is the library's behaviour,
not an adapter read.

## Default values

`flashdb_kv_create_with_defaults` gives the database up to `FLASHDB_KV_MAX_DEFAULT_VALUES` default
values. Each has a key of 1 to 16 bytes and a value of one or more bytes, and the keys must differ.
The adapter encodes the keys and keeps the library's list of defaults, and it reads the values from
the caller's memory, so the caller keeps them valid while the adapter lives. `flashdb_kv_create` is
`flashdb_kv_create_with_defaults` with no defaults.

The library writes the defaults when a mount finds that every sector header fails its check, which
is the case on blank flash, so the first format writes them. A mount of a database whose sector
headers are valid keeps the stored values, and writes no default.

The library's loop that writes the defaults does not keep the result of each write, and a power cut
in the first format can leave a default unwritten while the mount reports success. This is
[FlashDB#106](https://github.com/armink/FlashDB/issues/106). The test
`test_clean_cut_in_first_format_can_leave_a_default_unwritten` in
`tests/adapters/flashdb/test_flashdb_kv.c` cuts the first format before each of its 155 operations:
the 16 cuts in the sector erases make the format return `DEVICE_ERROR`, and the cut points 20 to 119
leave the first default absent after the mount.

## Scan target

`flashdb_scan_target` (in `adapters/flashdb/src/scan_target.c`) names the target `flashdb`. It
supports the layouts above, the STM32F407 ones as the geometries `4x16384-prog1` and `7x131072-prog1`.
The campaign for the common geometry is run with
`build/gcc/tools/run_scan flashdb 16x4096-prog1 <output.jsonl> <seed>`.

The build with `FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS=32` takes the geometry `16x4096-prog4`, the
word of the nRF52840 flash, and refuses the one-byte geometries. That tree is configured with
`cmake --preset gcc -B build/gcc-wg32 -DFLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS=32`, and its campaign
is `build/gcc-wg32/tools/run_scan flashdb 16x4096-prog4 <output.jsonl> <seed>`.

The default campaign runs on the two STM32F407 layouts as well. On `4x16384-prog1` and on
`7x131072-prog1`, each of the seeds `0x20261018`, `0x20261019` and `0x20261020` writes 38 records: 28
clean cuts, 8 torn programs, one weak-sector case and one nested recovery, over an update of 14
operations. Each seed has one weak-sector violation, at cut 629 on `4x16384-prog1` and at cut 4752 on
`7x131072-prog1`. Seeds `0x20261019` and `0x20261020` also have a torn program that leaves
`cut_partial_value`: at cuts 47 and 40 on `4x16384-prog1`, and at cuts 68 and 61 on `7x131072-prog1`.
The shortest choice sequences of the torn programs, `0,2,0,0,0,0,0,1,0,0,0,0` (seed `0x20261019`)
and `0,2,0,0,1,0,0` (seed `0x20261020`), replay to the same outcome on both layouts with
`replay_scan`, and `tests/regressions/flashdb/test_flashdb_recorded_cuts.c` pins them on both layouts.

## Recovery decisions on separate status reads

With the seeds `0x20261018` and `0x20261020`, one torn program during an update of an existing key
leaves a recovered store that matches neither complete state (`cut_partial_value`). The update was
never acknowledged. The recorded choice sequences replay to that outcome with `replay_scan`, and
`tests/regressions/flashdb/test_flashdb_recorded_cuts.c` pins them.

The library's update marks the old record as pre-deleted, writes the new record, then completes the
deletion (`set_kv`). In both cases the cut stops a one-bit status program, so one status bit is
unstable and each read of it draws a fresh value. The recovery mount reads that status byte several
times and takes its decisions on different reads:

- Seed `0x20261018`: the cut stops the old record's PRE_DELETE program (`0x3F` to `0x1F`).
  `check_and_recovery_kv_cb`, called by `_fdb_kv_load`, reads PRE_DELETE and calls `move_kv`.
  `move_kv` looks for a completed copy of the key with `find_kv_no_cache`, which reads the same
  record again. When that read sees WRITE, the old record counts as its own completed copy, `move_kv`
  skips the copy, and `del_kv` marks the record deleted. The key is gone.
- Seed `0x20261020`: the cut stops the new record's WRITE program (`0x7F` to `0x3F`) after the old
  record reached PRE_DELETE. During the recovery of the old record, `find_kv_no_cache` reads the new
  record as WRITE, and `move_kv` deletes the old record. The iteration of `_fdb_kv_load` then reads
  the new record as PRE_WRITE, and `check_and_recovery_kv_cb` marks it as a header error. Both
  records are gone.

The functions are in `third_party/flashdb/src/fdb_kvdb.c`. When the unstable bit keeps one value for
the whole recovery, as in a model without per-read instability, both cases recover a complete state.
`tests/regressions/flashdb/test_flashdb_recovery_status_reads.c` records the mount's reads of the
unstable byte and its programs, changes one draw at a time to show which reads decide, and replays
both cases with the bit fixed to 0 and to 1. `tests/regressions/flashdb/test_flashdb_recovery_draws.c`
pins the outcomes of the first case for whole draw lists. A missing key observed through `reopen` is
one of these outcomes, not a different path: `reopen` and the cold restart perform the same device
operations.

Under the fault model's unstable-read rule, the loss follows from the library's recovery code. The
rule rests on the vendor sources in `docs/fault-model.md`, which describe unstable areas after an
interrupted program; they do not measure how often a NOR bit changes between reads.

Two more recorded cuts of the same kind are pinned in
`tests/regressions/flashdb/test_flashdb_recovery_status_reads.c`. Seed `0x2026102D` at operation 163
leaves bit 6 of the status byte at 0x40 unstable (`0x3F` or `0x7F`), and seed `0x20261027` at
operation 156 leaves bit 5 of the status byte at 0x10 unstable (`0x1F` or `0x3F`). Each replays to a
`mount_divergence` violation, in which the second cold mount recovers a different state from the
first. Changing the second choice of a record from 2 to 1 removes the violation.

A separate finding is latent. `read_kv` in `third_party/flashdb/src/fdb_kvdb.c` ignores the result
of its header read and then decodes the status table from that header. When the read fails, the
status table is uninitialized. MemorySanitizer reports the use in `_fdb_get_status`
(`third_party/flashdb/src/fdb_utils.c`, line 133) through `read_kv` at line 357. The scanner's
torn-program cases draw from random choices that never run out, and a clean cut leaves no unstable
bits to draw from, so those draws do not fail a read; a replay whose draws run out does. A read also
fails after the power cut of the same library call: FlashDB goes on, each later read returns
`FSIM_STATUS_DEVICE_INTERRUPTED` and leaves its buffer unchanged, and valgrind memcheck
(`scripts/memcheck.sh`) reports the same use in `flashdb.kv`, `flashdb.scan` and
`shrink.scan_case`, in `_fdb_get_status`, `read_kv`, `find_kv_cb` and `fdb_calc_crc32`.
`scripts/valgrind.supp` suppresses the errors that start in those functions.
A clang build with MemorySanitizer, which `scripts/check.sh` does not run, shows the report for the
recorded torn program at operation 156 given one draw less than it needs:

```sh
cmake -S . -B build/msan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=clang \
    -DCMAKE_C_FLAGS='-fsanitize=memory -fsanitize-memory-track-origins -fno-omit-frame-pointer'
cmake --build build/msan --target replay_scan
build/msan/tools/replay_scan flashdb 16x4096-prog1 0x20261018 torn_program 156 0,2,0,1,1,0
```

The finding is a candidate for the library's read-error handling and is not classified.

## Tests

- `tests/adapters/flashdb/test_flashdb_word_units.c`, built only with
  `FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS=32`: the geometry that the 32-bit build takes, the three
  seeds of the one-byte test on the word unit, and odd key and value sizes, with every program aligned
  to four bytes.
- `tests/adapters/flashdb/test_flashdb_kv.c`: round trips, reopen, deletes, mounting an existing image,
  geometry and key limits, the single-adapter rule, and 10,000 seeded operations compared with the
  reference model after every step.
- `tests/adapters/flashdb/test_flashdb_scan.c`: the target name and its three layouts; the campaign
  for the seed 0x20261018 of the common geometry, which must report exactly two violations: the
  recorded recovery loss, and the weak-sector case, whose committed-state check fails after FlashDB
  accepted the update; and the default campaigns on both STM32F407 layouts for the three seeds, with
  their record counts and their violations by cut index and rule.
- `tests/regressions/flashdb/test_flashdb_recorded_cuts.c`: the two recorded torn-program sequences,
  replayed with `scan_replay_case`, with the rule and details of the recorded outcome.
- `tests/regressions/flashdb/test_flashdb_recovery_draws.c`: the cut image of seed `0x20261018` read
  with different recovery draws; the old value, and a missing key.
- `tests/regressions/flashdb/test_flashdb_recovery_status_reads.c`: the status bytes that the two
  recorded cuts leave unstable, the mount's reads of them and its programs, the reads that decide the
  outcome, and the complete state recovered when the bit keeps one value. The byte checks and the replays of
the cuts of seeds `0x2026102D` and `0x20261027` are in the same file.
