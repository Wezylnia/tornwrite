# SPIFFS Adapter

The adapter runs the SPIFFS 0.3.7 file system as a key-value store on a simulated NOR flash
(`flashsim`) and exposes it through the common `kvapi` interface. Each key is stored as two slot
files, and a replacement writes the slot that does not hold the current value. The library sources
are the pinned submodule in `third_party/spiffs`; the adapter contains the configuration, the flash
callbacks, the slot records and the glue.

## Flash layout

The adapter takes three layouts: 16 sectors of 4096 bytes, 4 sectors of 16384 bytes (the 16-Kbyte
sectors of the STM32F407) and 7 sectors of 131072 bytes (its 128-Kbyte sectors), each programmed one
byte at a time. `spiffs_kv_supports_geometry` in `adapters/spiffs/src/spiffs_kv.c` accepts them; any
other geometry is rejected with `SPIFFS_KV_STATUS_INVALID_ARGUMENT`. The adapter takes the sector size
and count from the device at create. `SPIFFS_KV_PROGRAM_UNIT_BYTES` in
`adapters/spiffs/include/spiffs_kv/spiffs_kv.h` is the program unit, one byte. The library has no gap on
these layouts: its indexes are 16 bits (`third_party/spiffs/src/default/spiffs_config.h` lines 349 to 360),
which hold the 3,584 pages of the 128-Kbyte layout.

The library configuration is in `adapters/spiffs/config/spiffs_config.h`. It sets the physical size,
the erase block and the log block of the sector size, and the logical page of 256 bytes. It also defines the exact-width
types the library expects, turns caching off so each write reaches the flash before the call returns,
and enables the magic word check, so a device without a file system is refused at mount. The
garbage-collection copy buffer is 64 bytes: a copy step of zero bytes never finishes a page copy.
The garbage-collection weights are the library's defaults: 5 for a deleted page, -1 for a used page
and 50 for erase age (`third_party/spiffs/src/default/spiffs_config.h`). ESP-IDF's SPIFFS component
uses the same values. Collection cleans the block with the highest score (`spiffs_gc.c`), so it
prefers blocks with many deleted pages, few used pages and an old erase.

## Device binding

The library passes the file system it operates on to every flash callback. The adapter stores itself
in that file system's user data (`spiffs.user_data`), so each callback reaches the flash of its own
adapter. Adapters on different devices run at the same time, and no state is shared between them.
The only call that passes no file system is `SPIFFS_probe_fs`, which the adapter does not use.

## Operations

| Operation | Behaviour |
|---|---|
| `spiffs_kv_format` | Erases every sector, then creates an empty file system. |
| `spiffs_kv_mount` | Mounts the file system already stored on the flash. An unformatted device returns `LIBRARY_ERROR`. An adapter from `spiffs_kv_create_with_check` also runs `SPIFFS_check` after the mount (see [Statuses of the check](#statuses-of-the-check)). |
| `put` | Reads both slots, writes the new record to the slot that is not current, and closes the file. |
| `get` | Returns the value of the current slot, copied from the bytes that its check read. `NOT_FOUND` for a key with no valid slot; `BUFFER_TOO_SMALL` without changing the output when the value does not fit. |
| `remove` | Deletes the older slot, then the current one; `NOT_FOUND` when neither slot is valid. |
| `sync` | Returns OK. Each file is closed after its write, so nothing is pending. |
| `reopen` | Unmounts, reopens the flash if a power cut interrupted it, and mounts the file system again. |
| `maintenance.collect` | `SPIFFS_gc_quick` with no free page allowed: it scans the blocks in order and erases the first block whose entries are all deleted, one block per call, and moves no page. `SPIFFS_ERR_NO_DELETED_BLOCKS`, the answer when no block qualifies, is OK, because a collection that finds nothing to reclaim has failed at nothing. The library's `SPIFFS_gc` is not used: it makes room for a given number of bytes and returns at once when there is room. The store has no transaction or snapshot members. |

Slot files are named `/` followed by the lowercase hexadecimal form of the key, then `.a` or `.b`.
A key of 1 to 16 bytes gives a name of at most 35 characters, within the library's 40-character name
limit. Empty keys are rejected.

## Slot record

A slot file holds one record: the generation (4 bytes, little-endian), the value length (2 bytes,
little-endian), the value, and a CRC32C (4 bytes, little-endian) over all the bytes before it. The
CRC32C is the Castagnoli polynomial, reflected, with initial value and final XOR `0xFFFFFFFF`
(`adapters/spiffs/src/crc32c.c`). A value length of zero or above 256 bytes
(`SPIFFS_KV_MAX_VALUE_BYTES`) is rejected, so every record fits a fixed buffer of the adapter: `put`
builds its record there, and nothing is allocated.

A slot is valid when its file has the size the header announces, its CRC32C matches, and it can be
read in full. The current slot is the valid slot with the higher generation; slot `a` wins a tie.
Each slot file is read once, into its own buffer, and `get` copies the value from the buffer it
checked. The value is never read from flash a second time, because an interrupted program can leave
bits that read differently at each read.

## Replacement and power cuts

`put` writes the record to the slot that is not current, with the next generation. The current slot is
not touched until the new record is complete, so a power cut at any flash operation of the write
leaves either the old value (the new slot is invalid or missing) or the new value (the new slot is
complete). A slot cut in the middle fails its CRC and is ignored. When the current generation is
`UINT32_MAX`, `put` returns `NO_SPACE` and leaves the value readable. A `put` whose record finds the
image full also returns `NO_SPACE`: SPIFFS reports `SPIFFS_ERR_FULL` when it opens or writes the record,
and the values stored before it stay readable. Any other failure of the record write is `IO_ERROR`.

`remove` deletes the older slot first and the current one last. A cut between the two leaves the value
in place and the remove unacknowledged.

The cut test in `tests/adapters/spiffs/test_spiffs_kv.c` cuts at every flash operation of one
replacement and checks that the recovered store holds the old or the new value.

## Scan target

`spiffs_scan_target` (in `adapters/spiffs/src/scan_target.c`) names the target `spiffs`. It supports
the three layouts above. The campaign is run with
`build/gcc/tools/run_scan spiffs <layout> <output.jsonl> <seed>`.

On the two STM32F407 layouts the same seed records 82 cases (16-Kbyte sectors, 37 flash operations per
update) and 226 cases (128-Kbyte sectors, 109 operations). Each has one violation, the weak-sector case,
at cut 86 and at cut 240 respectively, with `recovery_not_writable`; `test_spiffs_scan.c` pins these
counts.

For the seed `0x20261018` the campaign records 154 cases. Every cut leaves the old value or the new
one; the one violation is `recovery_not_writable`, a failed write probe of the weak-sector case.
`tests/adapters/spiffs/test_spiffs_scan.c` pins these counts; a change to `put` or to the flash model
changes the record count and must update that test on purpose.

The default target never calls `SPIFFS_check`. The scan measures the mount and read path that the store
uses after a power cut. The library's optional consistency check is not part of that path, so the
default target does not report on it.

The target `spiffs_check` (`spiffs_check_scan_target` in the same file) is the second configuration. Its
adapter comes from `spiffs_kv_create_with_check`, so every mount runs `SPIFFS_check` after the library's
own mount. In a campaign these are the recovery mounts after a cut, the reopen of the store, and the
mount after each restart of the maintenance workload; a restart without a cut is therefore counted with
the check's flash operations as well. The campaign is run with
`build/gcc/tools/run_scan spiffs_check <layout> <output.jsonl> <seed>`.

## Valgrind findings

`scripts/memcheck.sh` runs the tests under valgrind memcheck, and it reports two uses of an
uninitialised value that start in the library. `scripts/valgrind.supp` suppresses both, by the library
function that they start in.

- `spiffs_object_open_by_page` reads the object id of a page with a call whose status it does not
  check, and validates the object index header against that id. After a power cut every read
  returns `FSIM_STATUS_DEVICE_INTERRUPTED` and leaves its buffer unchanged, so the id is not set.
  `spiffs.kv` and `spiffs.scan` reach it.
- `spiffs_object_create` writes the object index header from a structure on its stack and never sets
  the three bytes of the field `_align`. Those bytes reach the flash, and with them whatever the stack
  held. Where the target sector is weak, the simulator chooses the outcome of each bit that a
  program clears, so the number of draws that the program makes depends on those bytes. `spiffs.scan`
  reaches it through a program in a weak sector, and `spiffs.kv` through the scan of the flash image
  that its test of a get makes for the record.

## Recorded cut with retry and preload

The recorded torn program of seed `0x20261029` (16x4096-prog1, operation 5861, with the retry and the
preload of the scanner's plan) completes 53 bytes of page 193. The span-0 entry of the object index
header is at bytes 53 and 54 of the page; at the cut it reads `df ff`, and the desired value is
`c2 00`. The truncate of the retried put finds that index invalid (`SPIFFS_ERR_INDEX_REF_INVALID`,
`third_party/spiffs/src/spiffs_nucleus.c` line 1818), leaves its loop (line 1819), and frees the span
in its working copy (line 1807). The header rewrite after the loop (lines 1921 and 1922) then
overwrites the error with OK. The next write into the span finds it free (`SPIFFS_ERR_INDEX_REF_FREE`),
and the put of the new value returns `-5` (`KV_STATUS_IO_ERROR`).

## Explored cuts

The lazy exploration of seed `0x20261018` (16x4096-prog1, with the completed units chosen) reports
three cases that `tests/regressions/spiffs/test_spiffs_explored_cuts.c` replays. Line numbers are those
of `third_party/spiffs/src/spiffs_nucleus.c`.

- **The size of a fresh index header.** `spiffs_object_create` writes a file's object index header
  with the size left at `0xffffffff` (line 941). The first write of a slot record programs the whole
  header page again, with the size and the span-0 entry (lines 1413 to 1424); in the update this is
  operation 248. When the cut completes 8 bytes and byte 8 is programmed, the size reads
  `0xffffff1a`. `spiffs_object_truncate` takes only `0xffffffff` and 0 as an empty file (line 1720),
  so the truncating open of the retried put computes index span 52 for that size and does not find
  its page (`SPIFFS_ERR_NOT_FOUND`, line 1788), and the put returns `-5` (`KV_STATUS_IO_ERROR`). With
  byte 8 left unchanged, the size reads `0xffffffff`, and the retried put commits.
- **The span-0 entry read by two mounts.** When the same cut completes 54 bytes, byte 54, the high
  byte of the span-0 entry, is unstable. A read of `0x00` gives the entry `0x0004`, the page of the
  new record; a read of `0xff` gives `0xff04`, which `spiffs_page_data_check` rejects (lines 14 to
  16). A first mount that reads `0x00` returns the new value, and a second mount that reads `0xff`
  returns the old one.
- **The block magic read by two mounts.** With the preload and the retry, operation 5854 programs
  the two-byte magic of block 1 at `0x010fc` after the block's erase (lines 249 to 253; the adapter
  sets `SPIFFS_USE_MAGIC`). When the cut leaves the second byte unstable, a mount that reads it as
  `0x04` takes the block as valid, and the retried put writes into it. A later mount that reads
  `0xff` takes the block for one that a cut stopped during its erase (lines 372 to 375) and erases it
  (lines 408 to 414), and the retried value is lost.

## Statuses of the check

`spiffs_kv_check_status` maps the status that `SPIFFS_check` returns: `SPIFFS_OK` to `OK`,
`SPIFFS_ERR_INTERNAL` (a flash access failed during the check) to `DEVICE_ERROR`, and every other
status to `LIBRARY_ERROR`. `SPIFFS_check` returns only the status of its last sub-check, the lookup scan
(`spiffs_hydrogen.c` 1098 to 1115): each sub-check overwrites `res`, so a finding of the lookup, index or
page check does not reach the caller. A failed check unmounts the file system again, so the mount
returns `DEVICE_ERROR` or `LIBRARY_ERROR`, and the reopen returns `IO_ERROR`.

Some statuses cannot come from the check through the adapter, and are mapped and tested directly:
`SPIFFS_ERR_NOT_CONFIGURED` and `SPIFFS_ERR_NOT_MOUNTED`, which the adapter's configuration and mount
rule out; `SPIFFS_ERR_NOT_A_FS`, which the library's own mount has already passed on the same image
(`spiffs_hydrogen.c` 132); and the `SPIFFS_ERR_CHECK_*` findings, which the check overwrites.

## A cut in a page move

With the maintenance workload of seed `0x5A88D1C3` (24 keys, 300 operations, the weights
`6,6,3,2,2,3,4,3,1`), the sample `3951,0,0`, a clean cut before flash operation 3952, a program that
does not start, leaves a page that holds a header and whose lookup entry is free. The third put of
key 4 opens its slot file `/04000000.a` for truncation. `spiffs_object_truncate` updates the object
index header (`spiffs_nucleus.c` 1919 to 1922), and `spiffs_page_move` programs the new header page
(837 to 842) before it programs the page's lookup entry (849 to 854). The cut falls between the two
programs. `spiffs_obj_lu_find_free` takes a page as free by its lookup entry alone (449 to 480), so
the write probe's `spiffs_object_create` programs a new header over the page without an erase (925
to 955): the probe's put returns OK and its get returns `NOT_FOUND`, which the campaign records as
`recovery_not_writable`. A torn program of the page leaves the same state. The same cut with the
program of the lookup entry completed reports no violation.

`SPIFFS_check` mends the state. Its lookup consistency check finds a page whose lookup entry is free
and whose header is used, and deletes an index page whose object has another index page
(`spiffs_check.c` 182 to 241). With it run on the recovered file system before the probe, the sample
reports no violation.

The library leaves that call to the user. `spiffs.h` 596 to 604 ties `SPIFFS_check` to `SPIFFS_info`
reporting more used than total bytes. The wiki FAQ of the library
(<https://github.com/pellepl/spiffs/wiki/FAQ>) says that the mount no longer runs the integrity
check and that the user invokes it ("How does spiffs handle powerlosses?"), for example at start-up
after a detected power loss ("When should I run SPIFFS_check?"). In this state `SPIFFS_info` reports
7,781 used bytes of 52,961 (24 keys), and the probe's get returns `NOT_FOUND`, which is not one of
the error codes that the FAQ lists. The default target never calls `SPIFFS_check` (see "Scan target"), so the scan and maintenance
campaigns of `spiffs` measure the default mount path of the library and report this state.

### With the check configuration

Under `spiffs_check` the choices `3951,0,0` do not reach this page move. Each mount runs `SPIFFS_check`
and takes its flash operations, so flash operation 3952 falls in workload operation 54, which reports no
violation. The same workload operation 107 at the same offset is reached by the choices `6838,0,0`, a
clean cut before flash operation 6839. Its recovery mount runs the check before the probe. The lookup
entry of page 11 reads `0x0000` (`SPIFFS_OBJ_ID_DELETED`, `spiffs_nucleus.h` 141). Its header flags read
`0x7a`: the flags are stored inverted, so bit 7 is cleared and `SPIFFS_PH_FLAG_DELET` (`spiffs_nucleus.h`
277) is set, which marks the page deleted. `SPIFFS_info` reports 7,530 used bytes, 251 fewer than the
default store. The probe's put and get succeed, and the sample reports no violation.
`tests/regressions/spiffs/test_spiffs_check_page_move_cut.c` pins both samples.

## A torn delete read twice by the check

`tests/regressions/spiffs/test_spiffs_torn_delete_flags_reads.c` pins a cut in which the oracle's two
passes read the flags byte of one index header page at two values. Operation 114 of the maintenance
workload of seed `0xC4B6F1D8` (24 keys, 300 operations, `16x4096-prog1`) deletes key 19, and the cut
tears the one-byte program that clears the index-deleted bit (bit 6, `SPIFFS_PH_FLAG_IXDELE`) of the
flags byte at address 6660 (flash operation 4302); bit 6 is unstable, so a read returns `0xF8`, the
live file, or `0xB8`, the deleted one.

- **Only the name lookup acts on the byte.** `spiffs_object_find_object_index_header_by_name_v`
  takes a page as the live file when the flags are `0xF8` (`spiffs_nucleus.c` 1662 to 1666). The
  adapter's `spiffs_kv_inspect_slot` calls `SPIFFS_stat` and then `SPIFFS_open`, and each looks the
  name up. `spiffs_stat_pix` (`spiffs_hydrogen.c` 730), `spiffs_object_open_by_page`
  (`spiffs_nucleus.c` 1169) and `spiffs_object_read` (1992) read the same page and use its size and
  name, so they read the byte without acting on it.
- **The check reads the key twice.** `oracle_check_cut_atomicity` reads the store against the state
  before the delete and, when that differs, reads it again against the state after it. In the
  recorded replay the first pass reads every lookup of key 19 as `0xB8`, and the get returns
  NOT_FOUND, which differs from the state before. In the second pass both lookups of one get read
  `0xF8`, the get returns the 16-byte value of the state before, and the pass differs from the state
  after: the check names `cut_partial_value`. The two other reads of the get, `spiffs_stat_pix` and
  `spiffs_object_open_by_page`, read `0xB8`.
- **Both lookups must read `0xF8`.** With the lookup of `SPIFFS_stat` alone or the lookup of
  `SPIFFS_open` alone reading `0xF8`, and with every read at `0xB8`, the replay reports no
  violation.

Each get reads the byte afresh and acts on its own lookup, so two gets of the same store can
return different results while the program of the byte is unsettled; that is the documented effect
of an unstable read (`docs/fault-model.md`, "Unstable read"). The test pins the exact outcome, the
choice sequence, the seven reads of the second-pass get with their addresses, sizes and values, and
the status of the previous get of the same key.

## Tests

- `tests/adapters/spiffs/test_spiffs_collect.c`: the collection: nothing erased on a fresh store, one
  block erased per call in block order, the cut that returns `IO_ERROR`, and the NULL adapter.
- `tests/adapters/spiffs/test_spiffs_check_mount.c`: the `spiffs_check` configuration: a formatted image
  mounted with the check and read back; the check's 560 flash operations after the library's 48 on
  this image; a default mount that a cut after its 48 operations does not reach; a cut on the first
  operation of the check, which fails the mount with `DEVICE_ERROR` and leaves the store unmounted; a
  reopen whose check is cut, which returns `IO_ERROR`; and each status of the mapping.
- `tests/adapters/spiffs/test_crc32c.c`: the check values of CRC32C and piecewise updates.
- `tests/adapters/spiffs/test_spiffs_kv.c`: round trips, reopen, deletes, mounting an existing image,
  mounting an unformatted device, two adapters on two devices at the same time, geometry and key
  limits, the exact bytes of
  a first record, a corrupt newer slot falling back to the older value, the power cut during a
  replacement, the value length limit, the generation limit, and 10,000 seeded operations compared
  with the reference model after every step.
- `tests/adapters/spiffs/test_spiffs_scan.c`: the target names and layout of `spiffs` and
  `spiffs_check`, and the campaign for the seed `0x20261018`, with the counts above.
- `tests/regressions/spiffs/test_spiffs_check_page_move_cut.c`: the page-move sample through the
  `spiffs_check` configuration: the choices `6838,0,0` reach the same move, and the store after the
  mount has the mended page (the lookup entry, the header and the used bytes) and the probe's put and
  get succeed, with no violation; the recorded choices `3951,0,0` reach workload operation 54, with no
  violation.
- `tests/regressions/spiffs/test_spiffs_recorded_cuts.c`: the recorded case of seed `0x20261029` with
  the retry and the preload, replayed with `scan_replay_case` and run by hand: the two bytes at the
  cut, the retried put, and a neighbour that completes 55 units, where the entry is whole.
- `tests/regressions/spiffs/test_spiffs_explored_cuts.c`: the three explored cases above, replayed
  with `scan_run_deferred_case`, each with every field of its outcome, beside a sequence of the same
  cut that reports no violation: the size byte left unchanged, or every read of the unstable byte
  giving 0.
- `tests/regressions/spiffs/test_spiffs_torn_delete_flags_reads.c`: the torn delete above, replayed with
  the maintenance harness through a hook that logs the reads of the flags byte for each get: the
  exact outcome, the seven reads of the second-pass get, the NOT_FOUND of the first pass, and three
  neighbours with no violation (each lookup alone reading `0xF8`, and every read at `0xB8`).
- `tests/regressions/spiffs/test_spiffs_page_move_cut.c`: the sample above, replayed with the
  maintenance harness through a hook that reads the recovered flash at the write probe: the exact
  outcome, the free lookup entry and the header page, the probe's OK put and `NOT_FOUND` get; the
  same sample with `SPIFFS_check` before the probe, with no violation, the value of key 4 before
  and after it and the probe's read-back value as literals; and the neighbour that completes the
  lookup entry.
