# Scan Campaign

The `run_scan` executable scans a deterministic one-key update against one storage library. It writes
JSON Lines v1 records with a recorded seed and every choice used by the simulator.

```sh
cmake --preset gcc
cmake --build --preset gcc
build/gcc/tools/run_scan littlefs 8x256-prog16 results.jsonl 0x20261018
```

The first argument names a scan target; the available targets are listed in `tools/scan_cli.c`. The
second argument names a flash geometry from the same file, and the target must support it. `8x256-prog16`
is 8 sectors of 256 bytes with 16-byte read and program units. `4x16384-prog1` and `7x131072-prog1` are
the geometries of the two STM32F407 boards of the [fault model](fault-model.md#board-profiles), with
one-byte read and program units. A scan device has the generic profile, so a scan on these geometries
takes neither the timing nor the endurance of the boards; a scan counts no time, and its workload erases
each sector far fewer times than the endurance. Unknown names exit with an error before the output file
is opened.

`16x4096-prog4` is 16 sectors of 4096 bytes with one-byte reads and 4-byte program units, the word of the
nRF52840 flash in the [fault model](fault-model.md). `littlefs`, `littlefs_in_place`, `littlefs_cross_pair`,
`flashkv`, `zms`, `zephyr_nvs` and `levelx` accept it. The default `flashdb` build programs one byte at a time, so `flashdb_kv_supports_geometry` in
`adapters/flashdb/src/flashdb_kv.c` refuses it. The build with `FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS=32`
takes it ([the FlashDB adapter](flashdb-adapter.md)). The other targets refuse it through the program unit that
their adapters fix: `spiffs_kv_supports_geometry` in `adapters/spiffs/src/spiffs_kv.c` and
`esp_idf_nvs_scan_supports_geometry` in `adapters/esp_idf_nvs/src/scan_target.c`. `run_scan` refuses the campaign with `SCAN_STATUS_INVALID_ARGUMENT`
(status -1) and exits with code 1.

`8x256-prog16` (sectors of 256 bytes, with 16-byte program units) is taken by `littlefs`,
`littlefs_in_place` and `littlefs_cross_pair`. `zephyr_nvs` accepts it, but its run stops with
`DEVICE_ERROR`, and `zms` refuses it through its one-byte read unit (the matrix below). The other
targets refuse it through their program units, which are one byte or four bytes (`flashkv`) or, for
FlashDB, the unit of its build, and FlashDB also refuses the
256-byte sectors. `levelx` refuses it through its sector size: a LevelX block needs three logical sectors of
512 bytes, and `levelx_scan_supports_geometry` accepts only `16x4096-prog1`, `16x4096-prog4`,
`4x16384-prog1` and `7x131072-prog1` ([the LevelX adapter](levelx-adapter.md#scan-target)).

`littlefs_cross_pair` accepts the geometries of `littlefs` that have at least four sectors, and refuses
the other volumes through `supports_geometry`. The three LittleFS targets complete their campaigns on
`16x4096-prog1`, `16x4096-prog4`, `8x256-prog16`, `4x16384-prog1` and `7x131072-prog1`.

The matrix gives, for each scan target and each campaign geometry, whether the target accepts it. Each cell
is one run of the tool from the flash-durability root, with seed `0x20261018` and a 5-second limit:

```
timeout 5 build/gcc/tools/run_scan <target> <geometry> <output.jsonl> 0x20261018
```

The cells use the `run_scan` binaries of `build/gcc` and, for the FlashDB row built with 32-bit write
granularity, `build/gcc-wg32`. A refused geometry exits with code 1 at once, and its error output reads
`Scan failed (status=-1, ...)` (`SCAN_STATUS_INVALID_ARGUMENT`). An accepted geometry runs its campaign and
writes a `scan_campaign_end` record: it exits with code 0 when the campaign has no oracle violations, and
with code 1 when it has some. So an accepted cell can still exit with code 1; the matrix records
acceptance only. An accepted cell still running when the limit ends exits with code 124, which only
`zephyr_settings` on `16x4096-prog1` does. `fails` marks a geometry that is accepted and then stops on its
first run with `SCAN_STATUS_DEVICE_ERROR` (status -3).

| Target | `16x4096-prog1` | `16x4096-prog4` | `8x256-prog16` | `4x16384-prog1` | `7x131072-prog1` | Refusal rule |
|---|---|---|---|---|---|---|
| `esp_idf_nvs` | accepted | refused | refused | refused | refused | one layout, fixed by `esp_idf_nvs_scan_supports_geometry` |
| `flashdb`, default build | accepted | refused | refused | accepted | accepted | the one-byte program unit of the build and the three layouts of `flashdb_layout_is_supported`; 256-byte sectors are refused |
| `flashdb`, `FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS=32` | refused | accepted | refused | refused | refused | the four-byte program unit of that build; the one-byte geometries are refused |
| `flashkv` | accepted | accepted | refused | refused | accepted | the 16x4096 layout takes one-byte or four-byte units; the 7x131072 layout takes one-byte units |
| `levelx` | accepted | accepted | refused | accepted | accepted | its layouts in `levelx_scan_layouts`; a LevelX block needs 512-byte logical sectors |
| `littlefs` | accepted | accepted | accepted | accepted | accepted | a sector size that is a multiple of the read and program units, and at least two sectors |
| `littlefs_cross_pair` | accepted | accepted | accepted | accepted | accepted | the `littlefs` geometries with at least four sectors |
| `littlefs_in_place` | accepted | accepted | accepted | accepted | accepted | none refused |
| `spiffs` | accepted | refused | refused | accepted | accepted | one-byte program unit (`spiffs_kv_supports_geometry`) |
| `easyflash` | accepted | refused | refused | refused | refused | one layout: 16 sectors of 4096 bytes, read and programmed one byte at a time (`easyflash_kv_supports_geometry`) |
| `zephyr_nvs` | accepted | accepted | fails | accepted | refused | NVS keeps a sector at 64 KiB at most; `8x256-prog16` is accepted by `zephyr_nvs_scan_supports_geometry` and its run stops with `DEVICE_ERROR` (the cause is not read here) |
| `zephyr_settings` | accepted | refused | refused | refused | refused | one layout with one-byte units (`zephyr_settings_scan_supports_geometry`) |
| `zms` | accepted | accepted | refused | accepted | accepted | one-byte reads only (`ZMS_SCAN_READ_UNIT_BYTES`); `8x256-prog16` reads 16 bytes |

The output path is opened in binary write mode and is replaced if it already exists. The seed accepts
C integer syntax, including decimal and `0x` hexadecimal. The process exits successfully only when
the campaign completes without oracle violations and the output file flushes and closes cleanly.

For the one-key update, the scanner first runs it once without a fault and records each flash
operation with the simulator's operation observer. It then tests both clean-cut phases at every
operation index. A torn program is armed only at indices whose recorded operation is a program, and a
torn erase only at indices whose recorded operation is an erase of the sector it names. Every target
is therefore armed on an operation of its own kind, and the summary's `skipped_target_count` stays
zero. Every interrupted update restarts the library cold: the adapter instance is destroyed, the flash
is reopened, and a new instance mounts the image. Nothing from the interrupted instance is reused, and
the scanner does not call the store's `reopen` operation.

The weak-sector case marks every sector weak with a torn erase that leaves every bit as it is, so a
new instance mounts the image the library wrote. A profile without a pre-program erase draws one
unchanged bit state per bit. The pre-programming profile draws the erase phase, then one value per
bit that reads the bit's own stored value, so a 0 bit reads 0 and a 1 bit reads 1 (`docs/fault-model.md`,
row "Torn erase by phase"). The marking draws from a driver of its own, and the record does not hold
those choices. From the mount on, weak programs and unstable reads draw from a
random driver seeded with the workload seed, so a weak program can leave each bit old, programmed or
unstable. The case then runs one update.

Every sector weak at once is a state that no single power cut leaves, since a torn erase marks only
the sector it interrupts. A violation of the weak-sector case is therefore a stress row of its own,
reported apart from the other cases and not counted as a defect of the library.

An update that the library rejects without a power cut stops the campaign with `IO_ERROR`; it is not
recorded as a case.

The campaign also tests a nested recovery interruption: it cuts an update, cuts the first mount
attempt while recovering that update, then reopens and mounts again. This is one recovery
interruption, not a sweep over arbitrary recovery depth.

## The SPIFFS configuration with the check

The target `spiffs_check` is the SPIFFS key-value store whose mounts run `SPIFFS_check` (see
[the SPIFFS adapter](spiffs-adapter.md#scan-target)). It takes the same geometries as `spiffs`, and its
campaigns apply the rules of "Checks of each case" unchanged. The check's flash operations are counted
like those of the store, so a cut at a given operation index falls in a different workload operation on
`spiffs_check` than on `spiffs`. A check status that the adapter maps to `DEVICE_ERROR` or `LIBRARY_ERROR`
fails the recovery mount, which the campaigns name `recovery_mount_failed`, as
[`maintenance.h`](../harness/maintenance/include/maintenance/maintenance.h) describes for
a library that does not mount after a power cut.

## Checks of each case

| Case | State check | Then |
|---|---|---|
| Clean cut, torn program or torn erase that interrupts the update | Cut atomicity, after the cold restart | Second cold mount, write probe |
| Fault target that the update reaches without an interruption | Committed state, on the live instance | Second cold mount, write probe |
| Fault target that the update never reaches | None | None |
| Weak sector, update accepted | Committed state | Second cold mount, write probe |
| Weak sector, update rejected | Cut atomicity | Second cold mount, write probe |
| Nested recovery | Cut atomicity, after the second recovery mount | Second cold mount, write probe |

The rules are those of [`oracle-rules.md`](oracle-rules.md). Cut atomicity accepts exactly the
complete state before or after the update; the committed state accepts only the state after it. The
checks run in the order of the table's columns, and the record names the first one that fails.

- **Second cold mount (mount divergence).** The value that the instance returns for the workload key
  is copied into a reference model, the instance is destroyed, and a new instance mounts the same
  flash; `oracle_check_mount_determinism` compares it with the copy. Only one instance exists at a
  time. A second mount that fails after the first one succeeded is recorded as `mount_divergence`.
- **Write probe.** On the instance of the second mount, the probe key, whose id follows the workload
  key's modulo 2^32 and which the workload never writes, must be absent (`ghost_value` otherwise:
  the never-written rule), and a 16-byte value under it must be written, read back and removed
  (`recovery_not_writable` otherwise).
- **Not applied.** The deleted-key rule: the one-key update deletes nothing.

The checks do not depend on the target. On ZMS (`zms`) every case applies the rules of its row of the
table, the second cold mount and the write probe, and the deleted-key rule is not applied, for the
reason above. The ZMS store passes the 32-bit key id to the library unchanged, so the probe key is
always an entry other than the workload key; for a key id of `0xFFFFFFFE` it is the id that ZMS
reserves, as [`zms-adapter.md`](zms-adapter.md#scan-target) describes.

On ESP-IDF NVS (`esp_idf_nvs`) every case applies the rules of its row of the table, as on ZMS. The
adapter stores each key under its hexadecimal name, so the probe key is always an entry other than
the workload key, and the deleted-key rule is not applied for the reason above.

A first mount that fails records `recovery_mount_failed` (`recovery_retry_mount_failed` for the
second recovery mount of the nested case) and runs no check. A mount whose library call runs out of
its read budget records `recovery_did_not_end` instead, for either mount, and runs no check. A call of the store that
returns an error status during a check is recorded as `store_error_during_check`; a check that the
oracle cannot run is recorded as `oracle_check_not_run`.

The scan is exhaustive over clean-cut indices and phases for this update. Torn-program and torn-erase
outcomes use one deterministic choice sequence per applicable target, and the weak-sector case one
seeded sequence; they do not enumerate every possible partial bit result. Each record's choice
sequence is the replay input for that particular case, and it includes the draws of the second mount
and the write probe. The format is documented in [`record-schema.md`](record-schema.md).

## Cutting a range of operations

The optional last argument `cuts=<first>-<last>` runs the campaign only at the operations `first` to
`last` of the update, both inclusive, counted from 1 as the cut index is. The tool reads it only as the
last argument, after the other optional words, and refuses any other text, and any range that does not
satisfy `1 <= first <= last <=` the update's operation count, with `INVALID_ARGUMENT`. Each operation of
the range gets the cases of a campaign. The weak-sector and nested recovery cases do not run, since they
are not cut points, so their counts in the summary are zero. `operations_per_update` in the summary is
the count of the whole update.

```sh
build/gcc/tools/run_scan zephyr_settings 16x4096-prog1 results.jsonl 0x20261018 cuts=1-200
```

## Retrying the interrupted update

The optional last argument `retry` runs a campaign in which an interrupted update is put again after
recovery:

```sh
build/gcc/tools/run_scan littlefs 8x256-prog16 results.jsonl 0x20261018 retry
```

A retry campaign runs the clean-cut, torn-program and torn-erase cases of every operation of the update.
Its weak-sector and nested recovery cases do not run, and their counts in the summary are zero. Each
record has `record_type` `scan_retry_result` and the fields of a `scan_result` record, as
[`record-schema.md`](record-schema.md) lists.

A case whose update was interrupted runs these checks after the cold restart. The first check that
fails is recorded:

1. Cut atomicity on the restarted instance, with no second mount.
2. The new value is put again on the same instance. Any status other than `OK` records
   `recovery_not_writable`.
3. The committed state, which accepts only the state after the update; then the second cold mount and
   the write probe, as in the table above.

A fault target that the update never reaches checks nothing. A record of a retry campaign is replayed
with the same `retry` word, as described below.

## Preloading the update

The optional word `preload` runs the campaign after filler puts have filled the store:

```sh
build/gcc/tools/run_scan zephyr_nvs 16x4096-prog1 results.jsonl 0x20261018 preload
```

The word can come with `retry`, in either order. Before its cases run, the campaign finds the smallest
count `k` of filler puts, from 0 to 4096, for which the uninterrupted update erases a sector. A target
that names a known plan for the seed returns that count without the search: `zephyr_settings` names
2039 for seed `0x20261018`, so the search from 0 is skipped for that seed. Filler put
`g` writes generation `g` of the filler key, which is the workload key's id plus 2. Each case runs after
the `k` filler puts, with the checks of the table above. The filler key is in the reference models, so
cut atomicity, the committed state and mount determinism cover it.

A target whose update reaches no erase within 4096 filler puts writes no records, and the summary line
prints `preload_not_reached=1`. The records of a preloaded campaign have the record type
`scan_preload_result`, or `scan_preload_retry_result` with `retry`, and the fields of a `scan_result`
record. The count `k` is not stored in a record: a replay with the word `preload` finds it again. The
LittleFS update in `8x256-prog16` already erases a sector, so its count is 0.

## Resident keys

The optional word `resident-keys` puts resident keys into the preload. It needs the word `preload`:
alone, or with a tool that does not take it, it is refused with a usage error. It may come with `retry`.

A resident key is a key whose value no update rewrites. Its id is the workload key's id plus 3 and then
one per resident put. Filler puts run as in the section above, and each filler put is then checked:

- The filler put is observed through the flash observer of the device, from its first program.
- When that first program starts a sector that is not marked, one resident is put into that sector. The
  resident's first program must lie in the same sector; otherwise the put is refused.
- A sector is marked when a resident is put into it. The mark is cleared when the sector is erased, so a
  marked sector that is erased takes a new resident at its next filler put.

The count `k` of filler puts is the smallest one for which the first erase of the uninterrupted update
lies in a sector that is marked when the update begins. A plan that is not reached by a count of 4096 is
reported as `preload_not_reached=1`. A store that refuses a resident put ends the search for that
configuration as not reached, with the same report. This is the case of a key-table limit, such as the
32 keys of flashkv.

The records of a campaign with resident keys have the record types `scan_resident_preload_result`, or
`scan_resident_preload_retry_result` with `retry`, and the fields of a `scan_result` record. The plain
`preload` records are unchanged. `replay_scan` takes the word too, and it takes the words `units` and
`collection` of the campaign tools, so that a record replays with the words of its family. `run_scan`
takes the same words; the other tools refuse them.

Filler put count of the erase plan for 16 sectors of 4096 bytes and seed 0x20261018, for each target,
measured at commit ce44a1a. The erase plan is the one of `scan_plan_preload`: the smallest count within
the bound of 4096 filler puts whose uninterrupted update erases a sector. Every target reaches its plan
within the bound, in both modes. The earlier campaigns keep the counts of the commits that they name.

| Target | Plain preload | Resident keys |
| --- | ---: | ---: |
| `esp_idf_nvs` | 628 | 613 |
| `flashdb` | 1244 | 1229 |
| `flashkv` | 77 | 1062 |
| `littlefs` | 26 | 52 |
| `spiffs` | 89 | 77 |
| `zephyr_nvs` | 168 | 2519 |
| `zms` | 125 | 1874 |

The collection plan of `scan_plan_collection` is the smallest count within the same bound whose
uninterrupted update makes a collection, as defined below. The workload family of the graded matrix uses
it as its preload. It is measured at commit ce44a1a as well:

| Target | Collection plan, plain | Erase plan, plain |
| --- | ---: | ---: |
| `esp_idf_nvs` | 628 | 628 |
| `flashdb` | 1244 | 1244 |
| `flashkv` | 1088 | 77 |
| `littlefs` | 26 | 26 |
| `spiffs` | 89 | 89 |
| `zephyr_nvs` | 2534 | 168 |
| `zms` | 1889 | 125 |

`levelx` is not in these tables. On 16 sectors of 4096 bytes its erase plan and its collection plan are
both 104 filler puts, on `4x16384-prog1` both are 92, and on `7x131072-prog1` both are 1517; the
resident-keys count is not measured. After 103 filler puts the uncut update has 18 operations and no
erase, and after 104 it has 34 operations and one erase, the collection of a block that held only
obsolete sectors (`tests/adapters/levelx/test_levelx_scan.c`, [the LevelX
adapter](levelx-adapter.md#preload)).

A *collection* is an erase, inside the uncut update, of a sector that held a byte not in the erased
state before the erase. It counts the reclaiming of written space, whatever the store calls it. The
flash observer reports each erase after it completes, so the scan keeps a mark per sector across the
update: the marks at the start come from the device before the update, a program marks each sector
that it leaves with such a byte, and an erase reads the mark of its sector and then clears it. A
collection is an erase whose mark is set. The test `scan.programmed_erases` pins the erases of each
target at its erase plan count, with their operations, sectors and marks; the test `scan.preload` pins
the collection plans of `flashkv`, `zms` and `zephyr_nvs`, with the count one filler put below each.

## Pre-programming erase

The optional word `pre-programming-nor` runs the campaign on the pre-programming NOR profile
(`fsim_profile_pre_programming_nor`). Its bit rules and its geometry are those of the generic profile,
and its erase starts with a pre-program step, so a torn erase draws a phase first: pre-program, erase or
recovery, as [`fault-model.md`](fault-model.md#faults) describes.

```sh
build/gcc/tools/run_scan littlefs 8x256-prog16 results.jsonl 0x20261018 pre-programming-nor
```

A deferred erase run (an erase cut of explore or of `replay_exploration`) under this profile is
refused with `DEVICE_ERROR`: the flash refuses the erase resolution at first access that such a run sets, with
`FSIM_STATUS_UNSUPPORTED_PROFILE` (`harness/flashsim/src/resolution.c`). A deferred program run, and a campaign,
run under this profile.

The word can come with `retry` or `preload`, in any order, each at most once. A campaign without the word
has the generic profile. Its records do not name the profile, so `replay_scan` and `shrink_choices` take
the same word to reproduce a record of this campaign. The exploration and sampling tools do not take the
word; they keep the generic profile.

## Running one torn program with a driver

`scan_run_torn_program_case` runs the torn-program case at one program operation of the update, with the
choices of a driver that the caller creates. The case draws its choices from that driver as the eager
campaign's torn-program case does. A driver seeded with the workload seed plus the operation's offset, as
the campaign seeds it, reproduces the campaign's outcome. The samples of
[`sample_cuts`](exploration.md#sampling-the-cuts-of-an-exploration) use the seeds of the workload seed
plus the offset plus `i << 32`, so their first sample is the campaign's case.

## Running one degradation case

`scan_run_degradation_case` runs the deferred torn-program case at one program operation of the update, with
no value change allowed and with the settling of the checkpoint on. Every deferred byte of the interrupted
unit is unstable, and every read of an unstable byte before the checkpoint observes one value, the read value
0 or 1. At the checkpoint, every byte that a read observed settles at the opposite value
([`flash-interface.md`](flash-interface.md)): with the read value 0 the settling sets the unstable bits of
those bytes, and with 1 it clears them. The second cold mount and the write probe check the flash that the settling leaves. The result is
that of a deferred run, with the number of settled bytes in `settled_byte_count`.

The number of completed units comes from the random driver seeded with the workload seed plus the cut's
offset, as in the eager campaign, so a configuration that chooses it is refused. The device has the generic
profile, or the pre-programming profile when the configuration asks for it. Neither has an endurance, and the
run arms no torn erase, so no end-of-life draw, no erase-phase draw and no weak-sector draw occurs.

The run applies the rules of the deferred case, in this order:

1. Cut atomicity on the recovered state of the first instance. With the retry switch, the retried update and
   the committed state after it come next.
2. The settling, at the checkpoint, only when the first checks pass: a run whose first check fails ends there
   with `settled_byte_count` 0.
3. The second cold mount (`mount_divergence`) on the settled flash.
4. The write probe (`ghost_value`, `recovery_not_writable`).

The deleted-key rule is not applied, for the reason that the table above gives.

`tests/harness/scan/test_degradation_case_rules.c` shows a run that reports each of `cut_partial_value`,
`mount_divergence`, with a FlashDB run whose divergence comes from the settling, `recovery_not_writable`
and, with the retry, `confirmed_write_missing`. No degradation run of the seven libraries on
`16x4096-prog1`, with the seeds `0x20261018` to `0x20261020` and each workload, reports `ghost_value`, and no
test shows a deferred run that reports it.

`scan_run_degradation_campaign` runs the case at every program operation of the update, in order, with the
read value 0 and then 1, and writes one `degradation_result` record for each run, as
[`record-schema.md`](record-schema.md#degradation-result-record) defines it. Its summary holds the number of
records and the number of runs that violated a rule. With the preload on, the update is the one that follows
the filler puts of the plan, and with the retry on, each run applies the retry's checks, as the second item
above says. The campaign refuses a configuration that chooses the completed units.

The `run_degradation` tool runs the campaign. It takes the words of `run_scan` (a library, a geometry, the
output file, a seed, and the optional words `retry` and `preload`), writes the records, prints the number of
records and of violating runs, and exits with status zero when the campaign and the output succeed,
whatever the runs found:

```bash
build/gcc/tools/run_degradation littlefs 8x256-prog16 degradation.jsonl 0x20261018
```

```text
records=6 violations=0
```

## Replaying one case

The `replay_scan` executable runs one case alone, from a record's fields:

```sh
build/gcc/tools/replay_scan flashdb 16x4096-prog1 0x20261018 torn_program 156 0,2,0,1,1,0
build/gcc/tools/replay_scan littlefs 16x4096-prog1 0x20261018 weak_sector 49 @choices.txt
```

The arguments are the library, the geometry, the seed, the fault model (`clean_cut`, `torn_program`,
`torn_erase` or `weak_sector`), the cut index, and the record's `choice_sequence` as comma-separated
values (empty for none), and the optional words `retry`, `preload` and `pre-programming-nor` for a record
of a retry, preloaded or pre-programming campaign. A sequence
too long to type, such as the 2,400 choices of the torn erase at
cut 105 of the LittleFS scan in `8x256-prog16`, is passed as `@` followed by the path of a file that
holds it. The cut index is the record's `cut_operation_index`, which counts from the start of the
flash. A torn erase finds its sector from the measured update, as the campaign does, and is refused
at an index whose operation is not an erase. A weak-sector case marks every sector weak with its own
choices, which are not part of the sequence, and its index must be the operation where its update
starts.

The output has one line: whether the cut happened (always 0 for a weak-sector case, which has no
cut), the violated rule or `none`, the details, and `choices_exhausted`. That last field is 1 when the
case asked for a choice after the sequence's last value. Such a replay is not the recorded case,
because the sequence was shorter than the case needs. The process exits successfully when the case
ran, whatever it found.

The replay runs the same code as the campaign, so a record replays to the same rule and details, after
the same checks. The nested recovery case is not replayable from this command; its record is described
in [`record-schema.md`](record-schema.md).


## Sampling cuts on a multi-key workload

The `sample_workload_cuts` executable cuts a long workload of many keys at randomly drawn flash
operations, where the one-key scan cannot reach: sector changes, collection, a full store and
restarts.

```sh
build/gcc/tools/sample_workload_cuts flashkv 16x4096-prog1 samples.jsonl 7 100 2000 100 50
```

The arguments are the library, the geometry, the output path, the workload seed, the key count, the
operation count, the restart interval and the sample count.

- **The workload.** The operations of `wl_generate` over the key ids 0 to the key count minus 1,
  applied through `kvapi`. After every restart-interval operations but the last, the library is
  restarted cold without a cut; an interval of 0 restarts nothing. A put that the library refuses
  with `NO_SPACE`, such as a new key in a full store, changes nothing and the workload goes on.
- **The measured run.** The workload first runs once without a fault on a freshly formatted flash.
  It records the flash operations of each workload operation and restart, the status of each
  operation, and the kind and address of each flash operation after formatting, numbered from 1 to
  `F`. A status other than `OK`, `NOT_FOUND` for a get, `NOT_FOUND` or `NO_SPACE` for a delete, or
  `NO_SPACE` for a put stops the campaign with `IO_ERROR`. It also notes the fewest live keys, of at
  least one, at which the library refused a new key or a delete.
- **The samples.** Sample `i`, counted from 0, draws from a random driver seeded with the workload
  seed plus `i << 32`. Its first choice is the cut, uniform over 1 to `F`. On a program or an erase
  a second choice picks a clean cut (0) or a torn operation (1); a read gets a clean cut. The fault's
  own choices follow from the same driver, so the record's choice sequence replays the sample with
  `scan_run_workload_sample` and a replay driver.
- **The checks.** The workload runs again from a freshly formatted flash until the cut stops it, and
  the library is restarted cold. A put or a delete that the library accepted in the measured run
  must leave the state before or after it; any other step, or a restart, the state before it. Both
  models track every workload key. Mount determinism and the write probe follow, as in
  [the checks of each case](#checks-of-each-case). The probe's key is the id equal to the key
  count, which the workload never uses. A recovered store that holds at least the full-store
  threshold of its run may refuse the probe's new key with `NO_SPACE`; that is not a violation. The
  threshold is the smaller of the library's declared key limit (`key_limit` of its scan target, 0
  when it declares none) and the fewest live keys, of at least one, at which the measured run
  refused a new key or a delete, and it is 0, so that no refusal is excused, when neither is known. A store
  below the threshold that refuses the probe is a violation. The same rule applies in the
  maintenance workload, which [the maintenance section](#running-the-maintenance-workload)
  describes.

The rules that the case applies, each shown reported by a test in
`tests/harness/scan/test_workload_sample.c`:

| Rule | When |
|---|---|
| `cut_partial_value` | A put or a delete is cut, and the store holds neither the state before nor the state after it |
| `confirmed_write_missing` | A restart or another step that changes nothing is cut, and a key live before it is missing or changed |
| `ghost_value` | The same, and a key absent before it holds a value: a never-written key or a deleted one; or the probe key holds a value |
| `mount_divergence` | The second cold mount differs from the first or fails |
| `recovery_not_writable` | The probe key cannot be written, read back and removed |
| `recovery_mount_failed` | The first mount after the cut fails |
| `recovery_did_not_end` | A library call of the first mount after the cut, or of the retry mount of the nested case, runs out of its read budget and does not return; the details give the read that exceeded it, with its address and length |

The deleted-key rule is applied through the models: a deleted key that holds a value after the cut is
reported as `ghost_value` by the committed state or as `cut_partial_value` by cut atomicity, not under
the name `deleted_key_resurrected`.

The summary line gives the records, the violations, `F`, the refused puts and the restarts. It
then gives the largest flash work of one put or delete of the uninterrupted workload, accepted or
refused, and of one restart: erases, program calls, program bytes, read calls and read bytes
(`largest_write_*`, `largest_restart_*`). Each field is the largest over the steps of its kind, so two
fields may come from different steps. For `flashkv` a put or a delete is one write and a restart is
one open, the calls whose bounds `fkv_worst_case_cost` reports.

## Running the maintenance workload

The `run_maintenance` executable runs a mixed workload of gets, puts, deletes, restarts,
collections, snapshot checks and transactions through the maintenance table of `kvapi`, against a
reference model, and cuts it at randomly drawn flash operations.

```sh
build/gcc/tools/run_maintenance flashkv 16x4096-prog1 maintenance.jsonl 39 3 14 2,3,1,0,0,2,3,3,1 4
```

The arguments are the library, the geometry, the output path, the workload seed, the key count, the
operation count, the nine weights of the operation kinds and, optionally, the sample count. The
weights are in the order of the counts of the [maintenance result record](record-schema.md#maintenance-result-record):
get, put, delete, restart, collect, snapshot check, transaction begin, transaction commit and
transaction abort. Without a sample count the tool runs the workload once without a cut and writes
one record. With one it runs the workload and writes one record per sample. It prints the records
written, the records that name a rule, the flash operations of the workload (0 without samples), the
puts and commits that the library refused and the rule of the uninterrupted run, and exits with 1
when any rule is named. A sampled run first runs the uninterrupted run. When that run violates a
rule, the tool writes its record, with the operation whose check failed, counts it as the one
record that names a rule, and stops before any sample.

- **The uninterrupted run.** Every executed operation is applied to the model as its status says. A
  get, a put or a delete that the model contradicts is a violation, and so is the whole state after a
  put, a delete, a restart, a collect, a commit or an abort. A library that lacks collection,
  snapshots or transactions skips the operations that need them and the run counts them as skipped.
  A put, a transaction put or a commit that the library refuses with `NO_SPACE` changes nothing in the
  model, and a refused commit is followed by the abort of its transaction.
- **The measured run.** The workload runs once more without checks, so that its flash operations
  are those of the workload alone, numbered from 1 to `F` after formatting. It records each step's
  kind, key and generation, whether the library accepted it, and whether it ran inside a transaction,
  and the fewest live keys, of at least one, at which the library refused a put or a delete.
- **The samples.** Sample `i`, counted from 0, draws from a random driver seeded with the workload
  seed plus `i << 32`: the cut, uniform over 1 to `F`; then, on a program or an erase, a clean cut (0)
  or a torn operation (1), a read getting a clean cut; the fault's own choices follow from the same
  driver. The record's choice sequence replays the sample with `maintenance_run_sample`.
- **The checks.** The workload runs from freshly formatted flash until the cut stops it, and the
  library restarts cold. What the recovered store must hold depends on the interrupted step, by
  models that track every workload key:
  - a put or a delete outside a transaction that the library accepted leaves the state before it or
    the state after it, one key at a time (`cut_partial_value`);
  - a commit that the library accepted leaves the state before the transaction or the state after
    it, all keys at once (`transaction_partial`);
  - a put or a delete inside a transaction, an abort and a commit that the library refused leave the
    committed state, and name `aborted_transaction_visible` when they do not;
  - a collect leaves the content that it found, and names `collect_changed_content` when it does not;
  - every other step, and a refused put or delete, leaves the committed state before it.

  Mount determinism and the write probe follow, as in
  [the checks of each case](#checks-of-each-case). The probe key is the id equal to the key count,
  which the workload never uses. A recovered store that holds at least the full-store threshold of
  its run may refuse the probe's new key with `NO_SPACE`; that is not a violation. The threshold is
  the smaller of the declared key limit and the fewest live keys, of at least one, at a refused put or a refused delete
  of the measured run, and it is 0 when neither is known. The scan campaign of
  [sampled cuts](#sampling-cuts-on-a-multi-key-workload) applies the same rule.

The rules that the sampled runs apply, each shown reported by a test in
`tests/harness/maintenance/test_maintenance_sample.c`:

| Rule | When |
|---|---|
| `cut_partial_value` | A put or a delete is cut, and the store holds neither the state before nor the state after it |
| `transaction_partial` | A commit is cut, and the store holds neither the state before the transaction nor the state after it |
| `aborted_transaction_visible` | A put or a delete inside a transaction, an abort or a refused commit is cut, and the store differs from the committed state |
| `collect_changed_content` | A collect is cut, and the content differs from before it |
| `confirmed_write_missing` | Any other step is cut, and a key live before it is missing or changed |
| `ghost_value` | The same, and a key absent before it holds a value; or the probe key holds a value |
| `mount_divergence` | The second cold mount differs from the first or fails |
| `recovery_not_writable` | The probe key cannot be written, read back and removed |
| `recovery_mount_failed` | The first mount after the cut fails |
| `store_error_during_check` | A call of the store returns an error status during a check, which answers none of the oracle's questions: a value, absent, too long for the buffer |
| `oracle_check_not_run` | The oracle cannot run its check, because of its arguments or its memory; a failure of the harness, not a rule of the library. `analysis/verdicts.py` leaves the cell of such a record not measured |

A record written before commit `a733d73` can name `oracle_execution_failed`, which covers a store error and a
failure of the oracle alike. `analysis/verdicts.py` counts it as a violation. No later record carries it.

The uninterrupted run applies `confirmed_write_missing` and `ghost_value` to every state, and its
own rules `collect_changed_content`, `snapshot_mismatch` and `aborted_transaction_visible`.
These rules are not applied in a run, with the reason:

| Rule | Reason |
|---|---|
| `snapshot_mismatch` in a sample | A restart drops the held snapshot, and a cut is followed by a restart, so no snapshot is held to be read |
| `cut_partial_value`, `transaction_partial`, `mount_divergence`, `recovery_not_writable`, `recovery_mount_failed` in the uninterrupted run | They need a cut or a restart, which the uninterrupted run takes only as steps of the workload |
| `deleted_key_resurrected` | Applied through the models: a deleted key that holds a value is reported as `ghost_value` or `cut_partial_value`, as in the sampling of multi-key workloads |

### Replaying a maintenance record

The `replay_maintenance` executable replays one sample of a record and prints the record that it
gets.

```sh
build/gcc/tools/replay_maintenance flashkv 16x4096-prog1 39 3 14 2,3,1,0,0,2,3,3,1 6,1,8,0,1,2,1
```

The arguments are the library, the geometry, the workload seed, the key count, the operation
count, the nine weights and the record's `choice_sequence`, as comma-separated values, the empty
string for no choices, or `@` and the path of a file that holds them. The record that it prints is
the one that `run_maintenance` wrote for that sample: the fault model, the cut, the interrupted
operation, the choices and the outcome, with the counts of the uninterrupted run, so a replay of a
record prints that record again. The tool exits with 0 whenever the replay ran, whatever rule the
record names, and with 1, printing no record and one diagnostic line to standard error, for
arguments that it refuses, choices that name no cut of the workload, and a workload whose
uninterrupted run violates a rule, which has no sample.
A trace file that cannot be written also gives the status 1, after the record is printed.

With the words `trace <file>` after the choices, the tool also writes the flash operations of the
replayed sample's device to the file, as `flash_operation` records. The device's trace holds the
operations of the format and mount, then the workload's operations numbered after them, with the
operation that a torn cut interrupted carrying the result -10, and then the operations of the
recovery that follows the cut: the mounts and the write probe. The index of workload operation `c`
is `c` plus the number of operations of the format and mount. The record printed is the same with
and without the trace.

## Tracing one case

The optional word pair `trace <file>` makes `replay_scan` write the flash operations of the replayed
case to `<file>`, as `flash_operation` records in the order they ran, besides its usual output:

```sh
build/gcc/tools/replay_scan flashdb 16x4096-prog1 0x20261018 torn_program 156 0,2,0,1,1,0 trace case-trace.jsonl
```

The words `retry`, `preload`, `pre-programming-nor` and `trace <file>` may come in any order, each at most
once. The trace
holds the operations of the case's own flash device from its first operation to the end of the case,
and not those of the devices that measure the update before it. The operation that a power cut
interrupted has the result `-10`; see [`record-schema.md`](record-schema.md#flash-operation-record).
The file is written only when the replay ran.

## Replaying a trace

The `replay_trace` executable applies a trace file to a device that has run no operation and writes one
[`trace_replay_result`](record-schema.md#trace-replay-result-record) record to standard output:

```sh
build/gcc/tools/replay_trace 16x4096-prog1 case-trace.jsonl 100 1000 2000000
```

The arguments are the geometry or the name of a board (`esp32-spi-nor`, `nrf52-flash`, `stm32f407-16k-sectors` or `stm32f407-128k-sectors`, whose geometry
and profile the device takes), the trace file, and the time that the device charges for a read byte,
a program byte and an erased sector, in nanoseconds. The scan tools take geometry names only: the
devices of a scan campaign have the generic profile, or the pre-programming profile with the word
`pre-programming-nor`. The record holds the counts of the applied
operations, the simulated time and the erase count of each sector, which is the wear that the case
puts on each sector. Records with a result other than 0 are counted and not applied. The process
writes no record and exits with an error when a line is not a record, an erase is not one whole
sector, or the device refuses an operation; its diagnostic names the number of the failing record.

## Shortening a choice sequence

The word pair `bytes <address> <length>` makes `replay_scan` print the stored value of each byte of the
range, in hexadecimal, as the device stands right after the update of the replayed case, before the
recovery mount. That update is the one the cut interrupts, or the whole update when the cut is never
reached. The line is `bytes_at_cut address_bytes=<address> length_bytes=<length> hex=<digits>`, and it
comes before the result line. The word refuses a length of zero, a range that reaches past the end of
the device, and a weak-sector case, which has no update to read after.

The `shrink_choices` executable takes the arguments of `replay_scan`, without the word `trace`, for a
case that violates a rule. Its optional words are `retry`, `preload` and `pre-programming-nor`:

```sh
build/gcc/tools/shrink_choices flashdb 16x4096-prog1 0x20261018 torn_program 156 0,2,0,1,1,0
```

It replays the case once to learn its rule, and then shortens the sequence, replay by replay, in four
steps. A change stays only while the replay still reports the same rule and its choices do not run out,
and a value that the driver refuses, one not below the bound of its choice, does not reproduce the rule
either, so that value keeps its place.

1. Each draw that is not 0, in order, is set to 0.
2. For each width from 8 values down to 1, a window of that many consecutive values is removed at each
   position from the first, and the same position is tried again after a removal. The values after the
   window move up, so a case with its draws on other reads, or with a shorter layout, is reached. A
   window of 8 values is the most, the draws of one read of one unstable byte.
3. The draws that the windows free are set to 0 again.
4. Trailing draws are removed one at a time.

The shortened sequence can describe another torn program than the recorded one, for example a tear in an
earlier byte of the same write, when that reports the same rule. The number of replays is at most 11
times the length of the sequence plus one, because each of the two zeroings, the trimming and the
windows of each of the 8 widths make at most as many replays as the sequence has values, and the same
case always gives the same sequence. The process writes the [`scan_result` record](record-schema.md#scan-result-record) of the
shortened case to standard output, and a line on standard error that gives the two lengths and the
number of replays. A case that does not violate a rule, or whose sequence is too short for it, is
refused with an error and no record.


## The durability comparison

`scripts/comparison-durability.sh <output directory> [jobs]` runs the durability measure of the comparison on the seven
libraries at `16x4096-prog1`. For each of the sixteen literal seeds, each library and each of the four
option sets (`plain`, `retry`, `preload` and `retry preload`), it runs:

- `run_scan`, the fault campaign of the one-key update;
- `run_exploration` with a value-change bound of 2, at most 4096 runs per case and pruning on;
- `sample_cuts` in the `per-bit` and the `per-byte` model, matched to the run counts of that
  exploration.

For each library and seed it also runs `sample_workload_cuts` with 24 keys, 2000 operations, a restart
every 50 operations and 1000 samples.

The output directory must be outside the repository. It receives the records of each tool run, the
output of each run, and `manifest.tsv` with one line per run: the exit status, the time in seconds, the
size of the records and the last line of the output. A violation makes its tool exit with status 1; the
script counts such runs and goes on. A preload run whose plan is not reached writes no records, and its
output says `preload_not_reached=1`. The script exits with status 0 when no tool run failed for another
reason.

The runs of one library and seed form jobs: the workload sampling, and for each option set the chain of
its scan, its exploration and the two samplings, which read the exploration's records. At most `[jobs]`
jobs run at once, by default as many as there are cores. Each tool run is deterministic and writes only
its own files, and `manifest.tsv` lists the runs in the order of the seeds, libraries and option sets,
so the records and every manifest column but the seconds do not depend on the number of jobs.
