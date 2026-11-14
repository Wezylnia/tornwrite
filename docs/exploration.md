# Lazy Exploration

The lazy discovery driver explores the outcomes of an interrupted program without drawing them at
random. Each torn-program case of the one-key update is explored as a tree of choices: a choice is
drawn when a byte of the interrupted program unit is first accessed, and an unstable byte draws its
value on each read. The rules are in [the fault model](fault-model.md#resolution-at-first-read).

## Running an exploration

Explore every program operation of the update of one library, and write one `explore_result` record
per case:

```bash
build/gcc/tools/run_exploration flashdb 16x4096-prog1 explore.jsonl 0x20261018 2 4096 on
```

The arguments are the library, the geometry, the output file, the workload seed, the largest number
of value changes that the device may make over a run, counted over all its unstable bytes together,
the number of runs that one case may
make, and `on` or `off` for state pruning. An optional last word, `retry`, runs each case with a retry of
the update after recovery, as [`scan-campaign.md`](scan-campaign.md#retrying-the-interrupted-update)
describes; its records are `explore_retry_result`. The optional word `preload` runs each case after the
filler puts of [`scan-campaign.md`](scan-campaign.md#preloading-the-update), and its records are
`explore_preload_result`; the two words together give `explore_preload_retry_result`. The optional word
`units` makes each case choose the number of units that its interrupted program completes, as the first
choice of every run (see "What an exploration covers"); its records have the word `units` after the
first word, as in `explore_units_result` and `explore_units_preload_retry_result`. The switch words `settle`, `mixed-bytes <n>`, `erase-deviations <n>` and `hold-reads` are described in
[the switches](#the-switches-of-an-exploration). The words come in any order, each at most once. The tool prints one summary line, and a preload whose plan is not reached adds
the line `preload_not_reached=1` and writes no records:

```text
records=8 runs=1281 pruned_runs=389 violating_runs=32
```

It exits with status zero only when no run violated an oracle rule and the output was written and
closed without error. A case that stops at the run limit has `complete` set to `false` in its
record; the exit status does not depend on it.

Replay one violating record with `replay_exploration`. Its arguments are the library, the geometry, the
exploration output and the number of the record in it, counted from 1. The record gives the seed, the
cut index, the value-change bound, the choice sequence, and the workload and switches of its
exploration, so no other word is given:

```bash
build/gcc/tools/replay_exploration flashdb 16x4096-prog1 explore.jsonl 2
```

The geometry is the one argument that the record does not give. The tool prints one line with the
same fields as `replay_scan`. The cut of a deferred case is always taken
at a program operation, so `cut_triggered` is always `1`:

```text
cut_triggered=1 violation_rule=cut_partial_value details=... choices_exhausted=0
```

## Checking double reads

`check_double_reads` runs one deferred case once with the double-read checker on each of its flash
operations, and writes one `double_read_event` record per event, as
[`record-schema.md`](record-schema.md#double-read-event-record) defines it:

```bash
build/gcc/tools/check_double_reads littlefs 8x256-prog16 539365400 33 1 2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 events.jsonl
```

The arguments are the library, the geometry, the seed, the cut index, the value-change bound and the
choice sequence, followed by the output file. The optional words `retry`, `preload` and `units` come
after it, and the switch words of [the switches](#the-switches-of-an-exploration) are not offered by this tool. The records are written after the run, in the order of
its events, with the choices that the run took, so `replay_exploration` replays a record's run from
its `choice_sequence`. The tool prints the number of events of each kind and the outcome of the run
on one line, and exits with status zero when the run and the output succeed, whatever its events:

```text
read_again_by_one_instance=5 read_again_by_a_later_instance=1 programmed_while_unsettled=0 programmed_without_a_read=0 violation_rule=none choices_exhausted=0
```

`explore_double_reads` takes the arguments of `run_exploration` with the words `retry`, `preload` and `units`, and explores every program operation
of the update in the same way, with the double-read checker on each run, pruned runs included. For each
case it writes the `explore_result` record, then one `double_read_site` record per site of the case, as
[`record-schema.md`](record-schema.md#double-read-site-record) defines it: the events of one kind with
one call stack over the runs of the case, in the order of their first event, with the choices of the
site's first run:

```bash
build/gcc/tools/explore_double_reads littlefs 16x4096-prog1 sites.jsonl 0x20261018 0 4096 on
```

It prints the summary line of `run_exploration`, followed by the number of sites and the events of each
kind, and exits with status zero when the exploration and the output succeed, whatever its events and
violations:

```text
records=3 runs=12 pruned_runs=0 violating_runs=0 sites=13 read_again_by_one_instance=20 read_again_by_a_later_instance=6 programmed_while_unsettled=0 programmed_without_a_read=0
```

`analysis/double_read_sites.py <executable> <records>...` prints the events of `double_read_event` and
`double_read_site` records as a Markdown table with the columns Library, Event, Site, Events, Runs and
Cases. It resolves each call stack with `analysis/call_sites.py`, which runs `addr2line -f -C` on the
executable that wrote the records, so C++ names come out demangled, with their parameter lists. The site
of an event is the first function of the library's logic above its flash layer: the stack is read outward
from the innermost function of the layer, past the layer functions that follow it, and the next function
is the site. The script lists the layer of each library with the part of the library's source it comes
from. A site record adds its event and run counts, and an event record adds one event and its run. A case
is a cut of one exploration, named by its seed, its cut, its value-change bound and its switches. Event
records and site records of the same runs are not given together, or their events count twice.

## The switches of an exploration

Four words set the device of every case of an exploration. Each word is optional, comes at most once,
and is off when absent. The record of each case holds its values in the four switch fields of the
[explore result record](record-schema.md#explore-result-record).

| Word | Argument | What it sets | Record field |
|---|---|---|---|
| `settle` | none | A completed program settles the unstable bits it reaches, as the device profile `program_settles_unstable_bits` does ([fault model](fault-model.md)). | `program_settles_unstable_bits` |
| `mixed-bytes <n>` | a positive integer `n` | Up to `n` deferred bytes may take a mixed outcome in resolution at first read. | `max_mixed_bytes` |
| `erase-deviations <n>` | a positive integer `n` | Interrupted erases resolve at first access, and up to `n` of their bytes may deviate from their base. | `max_erase_deviations` |
| `hold-reads` | none | A read of an unstable byte keeps its last value until a library instance mounts, which releases the holds. | `hold_reads_until_released` |

The number of `mixed-bytes` and of `erase-deviations` is the next argument after its word, and `0` is
refused for it, except for `erase-deviations` with the word `erase`, where `0` allows the base only.
Without `erase`, a record's `0` therefore means that its word is absent.

The word `erase` takes no argument. It cuts the erase operations of the update instead of its program
operations, and its records carry the cut kind `erase` after the cut index, where the others carry
`program`. The bound of `erase-deviations` applies to interrupted erases. Without `erase`, an exploration
cuts only program operations, so the word changes no run. The record still states the bound, so a
replay or a sample is made with the same switches as the exploration it reads.

## What an exploration covers

- One case per program operation of the uninterrupted update, cut at that operation.
- With `erase`, one case per erase operation of the uninterrupted update, torn at that operation. The
  walk draws the base of the erased sector and the state of each deferred byte at its first access, and
  every run runs the whole update, since an erase is not captured as a program request is.
- The choices of the interrupted unit: the state of each deferred byte at its first access, and the
  value of each unstable byte at each read. The number of value changes is bounded by the argument.
- The completed units of the torn program come from a random driver seeded with the workload seed
  and the operation's offset, as in the eager campaign, so each seed explores one cut position. With
  `units`, they are the first choice of every run, below the number of units of the program, so the
  walk explores every count in increasing order. A run whose driver refuses the count makes no cut,
  and `replay_exploration` reports it as a failed replay.
- Runs are depth first. With pruning on, a run that reaches a checkpoint state an earlier run
  reached stops there, unless it continues that state: its choices before the checkpoint equal
  those of the earlier run. A continuation runs to its end. The checkpoint comes after recovery and
  the first state check, before the second cold mount. With `retry`, the first state check is cut
  atomicity, and the checkpoint comes after the retry's put and its committed-state check. Pruning keeps
  the first violation of each
  case, as the unpruned walk finds it.

## What is not covered

- Clean cuts, weak-sector cases and the nested recovery case are not explored. They stay in the eager
  campaign (`run_scan`). Torn erases are explored only with the word `erase`.
- The tree of a case grows with the number of bytes that are accessed after the cut, and a program
  unit of more than one byte adds the bytes of the unit. The explorations therefore use the
  `16x4096-prog1` geometry, whose interrupted unit is one byte.
- With `units`, the tree of a case joins one tree per completed-unit count, so it grows with the
  number of units of the program. The walk takes the counts in increasing order, so a case that
  reaches its run limit leaves its largest counts unexplored.
- A case that reaches its run limit is incomplete. Its record says so, and its violations are the
  ones found before the limit.
- The state digest covers the flash state, the deferred and unstable markers, the last read values
  and the value-change count. It does not cover the library's own memory, which is rebuilt by each
  mount.
- Pruning compares states by a key of the state digest, the digest of the values that the first
  instance returned for every key of the case (the workload key and, after a preload, the filler
  key), and the workload key's value. The second cold mount is compared with all of those values,
  so two states that differ in one of them are different states.

## Sampling the cuts of an exploration

`sample_cuts` draws a budget-matched baseline for the cuts of an exploration. It reads the output of
`run_exploration` and, for each record, draws as many samples of its cut as the record's `run_count`:

```bash
build/gcc/tools/sample_cuts flashdb 16x4096-prog1 samples.jsonl per-byte explore.jsonl
```

The arguments are the library, the geometry, the output file, the model and the exploration output.
Each record of the exploration output gives the workload seed, the value-change bound, the workload
and the switches of its exploration, so each sample draws from the configuration of its own
exploration. The model is one of:

- `per-bit`: the eager torn program of the cut. Sample `i`, counted from 0, draws its bits from a random
  driver seeded with the workload seed plus the operation's offset plus `i << 32`, so sample 0 is the
  eager campaign's case.
- `per-byte`: the deferred run of the cut with the value-change bound, with drivers seeded in the same
  way and no checkpoint. With `units`, each sample draws its completed units from its own driver, as
  a per-bit sample does.

The tool writes one `sample_result` record per exploration record, as [`record-schema.md`](record-schema.md)
describes. Violations in the samples are data in those records, and they do not change the exit status:
it is zero when every record is written and the output closes cleanly.
