# Cross-library comparison

The comparison runs the seven storage libraries on the same simulated flash, with the same seeded
workload and the same power cuts, and reports one set of measures for each library. The records are
JSON Lines of [record-schema.md](record-schema.md#comparison-run-record). Tables and charts are made
from the records by a later analysis step; this document fixes what is measured and how. The code is in
`harness/comparison` and `tools/run_comparison.c`.

## Flash and workload

The standard configuration is built by `comparison_standard_config` in `harness/comparison/src/report.c`.

| Setting | Value |
|---|---|
| Geometry | 16 sectors of 4096 bytes, read unit 1 byte, program unit 1 byte |
| Program page | none: the page limit of the board is not applied to this layout |
| Timing | esp32-spi-nor board (`harness/flashsim/src/board.c`): read 160 ns per byte, program 11719 ns per byte, erase 400000000 ns per sector |
| Endurance | 100000 erases per sector (esp32-spi-nor board) |
| Keys and values | 4-byte key ids, 16-byte values (`WL_KEY_BYTES`, `WL_VALUE_BYTES`) |
| Keys | 24 key ids |
| Operations | 2000, drawn by `wl_generate` from the seed (GET, PUT, DELETE) |
| Restarts | a cold restart after every 50 operations, but not after the last |

The timing and the endurance of the board are used on the generic 16x4096 layout. The times are
simulated: they are sums of the timing of each flash operation, not measured wall-clock times.

### Seeds

Each library runs the sixteen seeds below, fixed before the first run, in this order: `0x4D2A7C91`, `0x9E13B5F0`,
`0x2C6F08A4`, `0xB71D3E66`, `0x5A88D1C3`, `0xE04F9B2D`, `0x17C3A6E8`, `0x6D92F40B`, `0xA5E01C7F`,
`0x3B4C8D59`, `0xF2171E06`, `0x8078A2B4`, `0x0E9D5C3A`, `0xC4B6F1D8`, `0x7150E92F`, `0xD9A3046C`.

## Measures

### Measured run

`comparison_measure_run` replays the workload on a freshly formatted flash with no power cut. It
writes one step per operation and one restart step per restart. Each step records its kind, its
status, the index of its operation, the number of flash operations before it, the flash work it did
(erases, programs and their bytes, reads and their bytes, operations) and its simulated time. The
run keeps the totals of the workload after formatting, the largest work of a put and of a restart,
the latency of each kind of step, and the payload.

- A get or a delete of an absent key and a put that finds no space are accepted. Any other status
  is an I/O error, and the run stops.
- The payload is the key and value bytes of each put that succeeded.
- The latency of a kind is taken over its steps: the mean is rounded down, the 99th percentile is
  the sample of rank ceil(0.99 n), and the worst is the largest sample. The restart kind is the
  open after a clean close: the library instance is destroyed and mounted again.

### Recovery at cut positions

Cut position j, from 1 to 16, divides the workload into 17 equal parts. Its threshold is
floor(j * 2000 / 17). The cut step is the first put at or after the threshold whose status is OK and
which did at least one flash operation. The power cut is a clean cut at the middle flash operation of
that put: the operation number F + ceil(n / 2), where F is the number of flash operations before the
put and n the number of flash operations of the put. A clean cut leaves that operation unstarted.

The cut run replays the steps before the cut step exactly as the measured run did, and each
operation must answer with the status of the measured run. Then:

1. The power cut interrupts the operation of the cut step, which fails with an I/O error.
2. The device is reopened and the library instance is mounted again. The work of this mount is the
   recovery work.
3. When the mount succeeds, one probe put writes key id 24, which is outside the workload keys, with
   generation 1. Its status is the probe status.

`interrupted_operation_count` is the number of flash operations that the cut step completed before
the cut: ceil(n / 2) - 1.

### Recovery progress under repeated interruption

The progress measure cuts the same put at each cut position and then asks whether a library keeps
the progress of a recovery that the power interrupts. A recovery is one cold restart: the device
is reopened, the library is mounted and, when the mount succeeds, the probe put is written.

1. The reference recovery runs without interruption on the flash that the cut left. Its flash
   operation count is W0, and the budget is ceil(W0 / d), where d is the tool's budget divisor, 2 by default.
2. On a second replay of the same cut, k recoveries run one after another, and the power is cut in
   each after the budget's operations. A recovery that finishes within the budget ends the sequence.
3. The final recovery runs without interruption; its work is Wk.

The counts k are 1, 2, 4 and 8, each on its own replay. Wk below W0 means that interrupted
recoveries leave progress behind; Wk equal to W0 means that they leave none; Wk above W0 means
that they make the next recovery longer. The erases of the interrupted and final recoveries, set
against those of the reference, are the extra erases of the interruptions.

### Wear

The erase count of each sector is read after formatting and after the run. The wear is the
difference, so the erases of formatting are not counted. The record keeps the sector count, the
endurance of the profile, the total erases, and the smallest and largest erase count of one sector.
The lifetime estimate is endurance times the operation count divided by the largest erase count of a
sector in the run. It is in workload operations, and it is null when no sector was erased. The
estimate assumes that the mix of this run repeats.

### Write amplification and erases per payload

Both are computed from the measured run. The write amplification is the program bytes of the run
divided by the payload, in thousandths. The erases per mebibyte of payload are the erases of the run
times 2^20 divided by the payload, in thousandths. Both are null when the payload is zero.

### Capacity

`comparison_measure_capacity` stores keys 0, 1, 2, ... with one value each, from a freshly formatted
flash, until the library refuses a put or 4096 keys are stored. It records the keys stored, the
status of the refusal, the key limit that the library declares, and the usable bytes: the stored keys
times 20 bytes (4-byte key and 16-byte value). The capacity does not depend on the seed, so it is
measured once per library.

The cap is 4096 because the standard flash of 16 sectors of 4096 bytes holds at most 65536 / 20 =
3276 pairs of these sizes, before any overhead. No library can store 4096 keys on it, so the
status at the stop is always the library's own refusal, never OK.

The key limit is 32 for flashkv, which takes it from the engine's `FKV_MAX_KEYS`, and 0 for the other
libraries, which declare none. flashkv refuses its 33rd key with the capacity status of the engine,
which the adapter maps to NO_SPACE.

SPIFFS stops at 104 keys with `NO_SPACE`. The record write of the 105th key returns
`SPIFFS_ERR_FULL`, which the adapter maps to `NO_SPACE`; the mapping is described in
[spiffs-adapter.md](spiffs-adapter.md#replacement-and-power-cuts). Each key is one SPIFFS file, which
takes an object index page and a data page, so 104 keys take 208 of the 256 logical pages of this
geometry. The other pages hold SPIFFS's own bookkeeping, such as the lookup pages of each block,
and the free space that it keeps for garbage collection.

### flashkv worst-case bound

The engine computes the most flash work that one write, one close and one open do on a geometry
(`fkv_worst_case_cost`). The bound records set that bound beside the observed worst work of the
run:

| Row | Bound | Observed worst |
|---|---|---|
| write | write of the engine | largest put of the run |
| close | close of the engine | not run: the flashkv adapter never calls the engine's close, so the row carries the bound alone |
| open | open of the engine | largest restart of the run |
| open_any_content | open of the engine, for any content | largest recovery mount of the cut runs |

Each row of the bound also carries its simulated time under the timing of the run, as
`bound_simulated_time_ns` of the record. On the standard configuration's 16-sector geometry, with the
esp32-spi-nor timing, the times are 840,784,040 ns for write, 832,721,368 ns for close, 1,248,450,648 ns
for open and 1,257,625,688 ns for open_any_content. The test
`test_bound_times_on_the_sixteen_sector_esp32_geometry_are_the_derived_literals` derives each of them by
hand.

### Endurance

`comparison_measure_endurance` (`harness/comparison/src/endurance.c`) runs one workload on a freshly
formatted flash until the library reaches the end of its life or the run reaches a cap on
operations, and records where the library first shows wear. It runs without power cuts.

- **The flash.** The standard flash of the comparison, with the endurance of the profile set by the
  run: the endurance is a parameter of the method, applied to the esp32-spi-nor profile, not a
  property of a chip. A run at 100 or 400 erases per sector reaches the end of life of its sectors
  in thousands of operations rather than in the 100000 erases of the board. Scaling the endurance
  down assumes that the work a library does for an operation does not depend on the erase counts
  of the flash. A library whose behavior depends on them, for example LittleFS, which after 100 erases
  of a metadata pair moves it to another block, does not scale linearly: its events at 100 erases
  do not predict its events at 400, and a result at one endurance is a result at that endurance.
- **The workload.** The operations of `wl_generate_mixed` with weights for GET, PUT and DELETE only,
  with a restart after every 50 operations but the last. The comparison mix has the weights 1, 1, 1
  over 24 keys, the stream of the comparison. The overwrite-heavy mix has the weights 1, 8, 1 over
  4 keys, so each key is rewritten often and the same sectors wear.
- **The end-of-life choices.** The device draws them from the random driver that the session seeds
  with the workload seed, one of the 16 seeds of the comparison, so a run replays from its seed.
- **The events.** Each event records the zero-based operation during or after which it happened,
  the payload bytes of the puts that succeeded so far, and the erase count of every sector at that
  moment. Only the first occurrence of each event is recorded.
  - `failed_flash_operation`: the first flash operation that the device failed, which a worn
    sector does by its end-of-life choice. It is noted at the end of the workload operation that
    was running, with the restart and the reads that follow that operation.
  - `user_visible_error`: the first operation that the library answers with a status that the
    workload does not accept: not OK, not NOT_FOUND for a get or a delete, not NO_SPACE for a put or a delete. A
    read of a key after a restart counts too.
  - `lost_acknowledgement`: the first answer that the model of the keys cannot explain.
  - `stop`: the end of the run.
- **The model of a key.** A put or a delete that the library answers with OK fixes the key at
  that state, which is the base. One that it answers with an error leaves the base or the state
  after it. After two or more errors before a read, the key holds the base; or absent, when a
  delete failed; or the value of a put that failed, which is any generation above the floor up to
  the highest generation of a failed put. The floor is the highest generation of any put that was
  answered with OK or an error before the base was fixed, by an update or by a read: a value that
  old was overwritten or deleted and cannot come back. A put that the library refuses for lack of
  space changes nothing. A get, a delete answered with NOT_FOUND and the read of every key after each restart
  are compared with the model: a read that no allowed state explains is a lost acknowledgement, and
  a read that an allowed state explains narrows the key to it. This finds the acknowledged write
  that reads back as another value, as an older generation or as absent, the acknowledged delete
  whose key is back, bytes that are not a value of the workload, another key's value, and a state
  that the failed updates could not have produced.
- **The stop.** One of three reasons: the cap, a restart that does not mount, or
  `COMPARISON_ENDURANCE_UNUSABLE_ERROR_COUNT` = 8 consecutive operations answered with an I/O
  error. The count is 8 because a library that can still move its data to another sector gets past
  a failing sector within a few tries, one for each sector that it retires; 8 is half of the 16
  sectors, so 8 consecutive errors mean that it makes no progress. The reads after a restart do not
  count. A different count moves only the stop and the operations run, not the events before it.
- **The totals.** The number of operations run, the flash operations that the device failed, and
  the puts that the library refused for lack of space. A refused put is not an error: libraries
  that hold fewer keys refuse puts from the start, and the count shows the refusals.

## Records

| Record type | Written | Holds |
|---|---|---|
| `comparison_run` | once per seed | totals, ratios, the latency objects, the largest works |
| `comparison_step` | once per step of the run | the work and the time of one step |
| `comparison_recovery` | once per cut position | the cut, the interrupted work, the recovery work and the probe |
| `comparison_wear` | once per seed | the sector erase counts and the lifetime estimate |
| `comparison_flashkv_bound` | four times per seed, for flashkv only | one row of the bound |
| `comparison_capacity` | once per library | the capacity measure |
| `comparison_endurance` | once per library, seed, mix and endurance | the events of one run to the end of life, with the erase counts |
| `comparison_recovery_progress` | 64 times per seed: each cut position with 1, 2, 4 and 8 interrupted recoveries | the reference, interrupted and final recoveries |
| `comparison_progress_oracle` | once after each `comparison_recovery_progress` record | the oracle check of the final recovery |

Field names and types are in [record-schema.md](record-schema.md).

## Running

The command `run_comparison` takes a library, a seed or `capacity`, and the path of the file that
receives the records. The library's own diagnostic lines go to standard output, so each run redirects
its output to a file of its own. Keep the raw records of a campaign outside the repository; the
examples use `~/comparison-runs/`. The name `spiffs_check` runs the SPIFFS configuration whose mounts run `SPIFFS_check`
([the SPIFFS adapter](spiffs-adapter.md#scan-target)); its records sit beside those of `spiffs`, which is
the default configuration. The name `littlefs_in_place` runs the LittleFS configuration whose puts run in
place ([the LittleFS adapter](littlefs-adapter.md#geometry-and-storage)); its records sit beside those of
`littlefs`. The names are listed in `tools/comparison_libraries.c`.

```bash
run_comparison flashkv 4D2A7C91 ~/comparison-runs/flashkv-4D2A7C91.jsonl > ~/comparison-runs/flashkv-4D2A7C91.out
run_comparison flashkv capacity ~/comparison-runs/flashkv-capacity.jsonl > ~/comparison-runs/flashkv-capacity.out
```

The command `run_endurance` takes a library, a seed (decimal, or hexadecimal with `0x`), a mix
(`comparison` or `overwrite`), an endurance in erases per sector, a cap on operations and the path
of the file that receives the `comparison_endurance` record. It prints one summary line to
standard output, after the library's own diagnostic lines: the operations run, the stop reason, the
failed flash operations, the refused puts and the operation of each event but the stop, or `none`.
Keep these records outside the repository as well; the example uses `~/endurance-runs/`.

```bash
run_endurance flashkv 0x4D2A7C91 overwrite 100 4000000 ~/endurance-runs/flashkv-overwrite-100-4D2A7C91.jsonl > ~/endurance-runs/flashkv-overwrite-100-4D2A7C91.out
```

The command `measure_recovery_progress` takes a library, a seed, the path of the file that receives the
records and, optionally, a budget divisor, 2 by default. It writes the `comparison_recovery_progress` and
`comparison_progress_oracle` records of that seed and no others.

```bash
measure_recovery_progress flashkv 4D2A7C91 ~/progress-runs/flashkv-4D2A7C91.jsonl > ~/progress-runs/flashkv-4D2A7C91.out
```

The command `trace_recovery_progress` measures one record of that kind, for a library, a seed (decimal,
or hexadecimal with `0x`), a cut position and a count of interrupted recoveries. It writes the record,
and the flash operations of the measure's two replays as `flash_operation` records, through the
library's operation observer: first the replay of the reference recovery, then the replay of the
interrupted and the final recoveries. Each replay's device starts at operation index 1 with its
formatting. The first replay ends with the reference recovery's `reference_work.operation_count`
operations; the second ends with the final recovery's `final_work.operation_count` operations, and
before them each interrupted recovery's `budget_operation_count` operations, the last one first.

```bash
trace_recovery_progress littlefs 0xB71D3E66 1 8 ~/progress-traces/record.jsonl ~/progress-traces/trace.jsonl > ~/progress-traces/out.txt
```

## Analysis

`analysis/run_analysis.py` writes the tables and the charts from the raw records. Each input is optional, and
each one that is given writes its table: `comparison.md` from the comparison records, `footprint.md` from the
footprint records and `durability.md` from the durability records. The charts are pgfplots figures in the
`charts/` directory of the output: the 99th percentile latency, the recovery time, the lifetime, the write
amplification, the erases per payload, the capacity, and the put and restart latency over the run of each library at seed 0x4D2A7C91
from the comparison records, the ROM and the RAM of each library from the footprint records, and the scan
violations of each library by rule from the durability records. The analysis also writes `board.html`, a static
page with every table of the inputs that were given. The `--progress` input reads the recovery progress records
and writes `progress.md` with its two tables, a part of `board.html` and the chart
`recovery-progress-by-interruptions.tex`, which plots the mean final recovery work of each library, per thousand
of the reference recovery, against the count of interrupted recoveries.

The put and restart latency figures are small multiples: one panel per library, all on one millisecond scale. The put
panel plots the largest put of each window of 10 puts, and the restart panel plots each restart. The flashkv panels
carry a dashed line at the flashkv bound of the kind: the write bound for puts and the open bound for restarts. The
analysis stops with an error when a flashkv put or restart of any seed takes longer than its bound, or when a bound
record has a schema version other than 2.

```bash
python3 analysis/run_analysis.py --comparison ~/comparison-runs/records --progress ~/progress-runs --out ~/comparison-runs/tables
```

Each measure of a library has a pooled value, computed over all the records of the library, and the minimum,
median and maximum of its values in the seeds. The tables hold integers only: means and medians round down,
and the median of an even count is the rounded down mean of its two middle values. A library's pooled
values are:

- the mean, the 99th percentile and the worst simulated time of each operation kind, over all its steps;
- the recovery mean and worst, over all its cut positions;
- the lifetime in user bytes, the endurance times the payload, divided by the largest erase count of a sector;
  the seeds without any erase are left out of the pooled value;
- the write amplification and the erases per mebibyte of payload, from the sums of the seeds;
- the capacity and the flashkv bound, which have one value per library and no spread.

The durability tables count the violating records of each campaign family by oracle rule, pooled over the
seeds and the option sets. The weak-sector cases of the scan campaign are counted in a column of their own.
The script does not classify the violations; that is done by hand, and the classes are not in the tables.

## Limits

- Times are simulated from the timing of the board. They are not measured on a chip, and they do not
  include the time of the host or of the library's own computation.
- The timing and the endurance of the esp32-spi-nor board are used on a 16x4096 layout without its
  256-byte program pages. A library with a page limit is not held to that limit here.
- The cut positions are 16 of the 17 equal parts of the workload. Each cut is one power cut in one
  put, so the measures say nothing about every cut of the workload.
- The lifetime estimate comes from one run of 2000 operations and assumes that the run repeats.
- The endurance runs use a scaled endurance as a parameter of the method. A result at 100 erases per
  sector says where a library shows wear at that endurance, and says nothing about a chip.
- After two or more failed updates of a key before a read, the model allows every generation from
  the base up to the highest failed put, so the value of a put that the library refused for lack of
  space inside that range is not reported as a lost acknowledgement.
- The capacity is the library's own refusal: the 4096-key cap is above the 3276 pairs that the standard flash holds.
- The flashkv close row is not run, because the flashkv adapter does not call the engine's close.
