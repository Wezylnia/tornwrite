# Lazy Exploration

The lazy discovery driver explores the outcomes of an interrupted program without drawing them at
random. Each torn-program case of the one-key update is explored as a tree of choices: a choice is
drawn when a byte of the interrupted program unit is first accessed, and an unstable byte draws its
value on each read. The rules are in [the fault model](fault-model.md#resolution-at-first-access).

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
first word, as in `explore_units_result` and `explore_units_preload_retry_result`. The optional words
`resident-keys` and `collection` choose the preload of
[resident keys](scan-campaign.md#resident-keys) and of the collection plan; each needs `preload`, and they
exclude each other. The switch words `settle`, `mixed-bytes <n>`, `erase-deviations <n>` and `hold-reads` are described in
[the switches](#the-switches-of-an-exploration). The words come in any order, each at most once. The tool prints one summary line, and a preload whose plan is not reached adds
the line `preload_not_reached=1` and writes no records:

```text
records=8 runs=1281 pruned_runs=389 violating_runs=32
```

It exits with status zero only when no run violated an oracle rule and the output was written and
closed without error. A case that stops at the run limit has `complete` set to `false` in its
record; the exit status does not depend on it.

The optional word `plan=<n>` gives the preload plan of the cases: the number of filler puts that the
update reaches, which is at most the largest count of [`scan.h`](../harness/scan/include/scan/scan.h).
The word `plan=none` gives a plan that is not reached. The cases then run under the given plan, and the
tool does not search for it. Given the plan that the search finds for the same library, geometry
and seed and the words preload, resident-keys and collection, the records are the same. The word
needs `preload`, comes at most once, and is a usage error when its count is malformed or above the
largest count. `find_preload_plan <library> <geometry> <seed> [words]`
prints the plan that the search finds for the same words, as the line `reached=<0|1> filler_put_count=<n>`.

The tool flushes the output file after each record, so the file holds a record as soon as its case ends.
Two optional words report how far the campaign is while it runs. Neither writes to standard output or
standard error, and the records and the summary line are the same bytes as those of a run without
them. Each word comes at most once, needs a file name, and is a usage error otherwise.

The word `status=<file>` rewrites the file after every run, with one line:

```text
case=5 cases=8 cut=161 runs=1000 violating_runs=0 total_runs=1480
```

`case` is the number of the case among the `cases` cases of the campaign, `cut` is the index of the
case's cut operation, `runs` and `violating_runs` count the runs of the case so far, and `total_runs`
counts the runs of the whole campaign so far, this run included. The tool writes the line to
`<file>.tmp` and renames that file over `<file>`, so a reader sees one whole line and the line replaces
the one before it. The modification time of the file moves after every run, so a run that does not
end shows as a file that stops changing. A campaign with no case writes no status file. The line
holds no time, and the explorer reads no clock. A status file that cannot be written stops the run at
its first run.

The word `progress=<file>` appends a progress file: one line after every 1000th run of a case and one
when the case ends, in the form

```text
case=5 cases=8 cut=161 runs=1000 violating_runs=0 ended=0
```

The first five fields are those of the status line, and `ended` is `1` on the line that follows the
case's last run and repeats the counts of the case's record. A case of fewer than 1000 runs writes
only its ending line. The tool flushes the file after each line. A file that cannot be opened stops
the run before any case.

`explore_run_campaign_with_progress` of [`explore.h`](../harness/explore/include/explore/explore.h)
takes the two files as a stream and a path, with the number of runs between the lines of a case.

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

The `choice_sequence` of a record holds the choices of its first violating run, and none when no run
violated a rule. A record without a violating run replays as its run only when that run draws no
choice. When the choices end before the run does, the replay driver refuses the next draw and the
replay runs a different case, so the tool writes `The choices of record N end before its run does` to
standard error and exits with status 1. `choices_exhausted` is therefore `0` in every line that the
tool prints.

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

`explore_double_reads` takes the arguments of `run_exploration`, with the optional words `retry`, `preload`
and `units` and two of its own: `runs`, which also writes one
[`double_read_run_result` record](record-schema.md#double-read-run-result-record) per run, and
`cuts=<cut,...>`, which explores only the listed cuts. It explores every program operation of the update,
or the listed ones, in the same way, with the double-read checker on each run, pruned runs included. For each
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
| `mixed-bytes <n>` | a positive integer `n` | Up to `n` deferred bytes may take a mixed outcome in resolution at first access. | `max_mixed_bytes` |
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
- The state digest does not cover the library's own memory, which each mount rebuilds. The fields that
  it does cover are listed in condition 3 of
  [the argument for pruning](#claim-2-stopping-at-a-checkpoint-state-is-sound).
- Pruning compares states by a key of the state digest, the digest of the values that the first
  instance returned for every key of the case (the workload key and, after a preload, the filler
  key), and the workload key's value. The second cold mount is compared with all of those values,
  so two states that differ in one of them are different states.

## Resolution at first access against the eager draws

The eager mode draws every bit of the interrupted unit of a torn program at the cut. An exploration
draws the state of each byte of that unit when the byte is first accessed, and the value of an
unstable byte at each read. This section states what the walk keeps of the eager model, under which
conditions, which code guarantees each condition and which test exercises it. It then states why a
run that reaches a checkpoint state that an earlier run reached can stop without losing an outcome,
and it lists the limits of the claims.

Notation. A case is one program operation of the workload, and `c` is its completed-unit count (the
first choice with `units`). `W(b, s, m)` is the walk of a case with the value-change bound `b`, the
settling program `s` (`on` or `off`) and the mixed-byte bound `m`. An eager pattern of a unit of one
byte with `n` eligible bits sets each eligible bit to programmed or to unchanged, which gives `2^n`
patterns; `E` is the eager torn program at count `c` with one of them. The outcome of a run is its
rule and details, or `none` for a clean run.

### Claim 1: one byte, no value changes, a settling program

For a case whose interrupted unit is one byte with `n` eligible bits, and for each count `c`, the
distinct outcomes of `W(0, on, m)` with `m >= 1` equal the distinct outcomes of `E` over the `2^n`
patterns.

Conditions and proof steps:

1. **A deferred byte is invisible until its first access.** `fsim_defer_interrupted_unit`
   (`harness/flashsim/src/resolution.c`) leaves the stored bits of the unit at `1` and records the
   eligible bits in the deferred mask. The store reaches a byte through three paths, and each
   resolves the byte before it uses it: a read (`fsim_materialize_resolving_read` calls
   `fsim_observe_range`), a program (`fsim_resolve_deferred_range`, called in `access_program.c`) and an
   interrupted erase of the sector (the same call in `access_erase.c`). A complete erase clears the
   deferred bits of its sector without a draw (`fsim_clear_resolution_range`). So no decision of the
   store depends on a deferred byte before its draw. The state digest covers the deferred masks, so a
   device with a pending draw differs from one without it.
2. **The draw offers each eager pattern once.** `fsim_resolve_program_deferred_byte` draws unchanged,
   programmed, unstable and, while `mixed_byte_count < max_mixed_bytes` and at least two bits are
   deferred (`fsim_deferred_state_count`), mixed. A mixed byte draws one of the `2^n - 2` proper
   non-empty subsets of its deferred bits (`fsim_resolve_mixed_byte`). Unchanged is the empty subset
   and programmed is the full one, so the draw covers all `2^n` patterns once each. For `n = 1` there
   is no mixed state, and the two patterns are the two states.
3. **The outcome of a byte does not depend on the order of the draws.** The outcomes of a byte depend
   on its deferred mask and on the bounds. With `m` at least the number of interrupted bytes (one),
   the mixed bound does not couple bytes. The eager mode draws the bits in address order at the cut,
   and the walk draws them in access order, and both give the same set of assignments.
4. **A byte that nothing accesses cannot change an outcome.** Every check of the oracle reads through
   the store, so it reaches flash only through the paths of condition 1. A byte that no run accesses
   stays deferred and enters the digest as pending.
5. **An unstable byte with `b = 0` answers like a programmed or an unchanged byte.** With `b = 0`,
   `fsim_draw_unstable_value` draws the value at the first read of the byte and keeps it for every
   later read, since the value-change count equals the bound from the start. With `s = on`, a program
   that requests `0` for an unstable bit stores `0` and clears the mark, and a request of `1` leaves
   the mark. In each case the byte reads `0` or `1` as a programmed or an unchanged byte reads, so an
   unstable run repeats an outcome of the other states.
6. **The walk is complete.** `explore_next_sequence` (`harness/explore/src/sequence.c`) raises the
   last value that is below its bound and drops the values after it, and `explore_walk_sequences`
   (`harness/explore/src/case.c`) runs sequences until none can grow, and sets `complete` only then. Every
   sequence of choices that the recorded bounds admit is a run, so no branch is skipped before the run
   limit.

Tests. The four tests `test_two_program_store_walk_matches_eager_patterns_at_both_programs`,
`test_marker_first_store_walk_matches_eager_patterns_at_its_record`,
`test_double_read_store_walk_matches_eager_patterns_at_body_and_marker` and
`test_repair_store_walk_matches_eager_patterns_at_body_and_marker` of
`tests/harness/explore/test_resolution_against_eager_draws.c` compare, for each count `c`, the outcome sets of
the walk (unstable runs included) with those of the eager patterns. They run on four stores and the
seeds `0x20261018`, `0x20261101` and `0x20260314`, with `b = 0`, a settling program, `m = 1` and the run
limit 65,536; where the walk draws the byte, they also compare its programmed, unchanged and mixed runs one
for one with the patterns. The comparison is per count, because a comparison of whole multisets hides outcomes
that trade places between counts. Condition 6 is tested by the `test_successor_*` tests of
`tests/harness/explore/test_explore_sequence.c`. Conditions 1, 3 and 4 are argued from the code, and the
equality of the outcome sets exercises them.

### Claim 2: stopping at a checkpoint state is sound

A run that reaches the checkpoint in a state that an earlier run reached, and does not continue that state,
is stopped. For a case whose walk with pruning off is complete, stopping loses no outcome: every outcome of
the stopped run's remaining part is an outcome of the earlier run's remaining part, which the depth-first
walk ran first. The existence of a violation, its rule and details, and the first violating run in
depth-first order are therefore the same with pruning on and off. The pruned walk makes no more runs than
the unpruned one, so it is complete too. Under a run limit, the walk with pruning off can stop before the
first violation that the pruned walk reaches, so a case that reaches the limit with pruning off is outside
the claim.

Conditions and proof steps:

1. **A run is a function of its choice sequence.** The library under test, the workload, the oracle's
   reference and the device are deterministic, and every nondeterministic decision goes through the choice
   driver. Two runs with equal choices before the checkpoint reach equal states.
2. **The future after the checkpoint is a function of the flash state, the first instance's values and
   the remaining choices.** `scan_continue_after_copy` (`harness/scan/src/case_checks.c`) destroys the first
   instance with `scan_destroy_adapter` before it calls the checkpoint, so no library memory crosses the
   checkpoint. The second cold mount builds a new instance from flash only (`scan_compare_second_mount`), and
   the oracle's reference is fixed by the case. The draw bounds that the remaining choices meet depend only on
   the device state, so one state gives one tree.
3. **The digest covers every device field that a later access can read.** `fsim_device_get_state_digest`
   (`harness/flashsim/src/state_digest.c`) covers the storage, the unstable masks, the deferred masks, the last
   read values, the weak sectors, the value-change count, the mixed-byte count when it is not zero, the erase
   bases and the deviation count on a device that resolves erases, the read holds on a device that holds reads,
   and the interrupted flag. It leaves out the erase counters, the statistics and the time. The erase counters
   change a later access only for a profile with an endurance (`endurance_erases`), and the two profiles
   that a case uses (`fsim_profile_generic_nor`, `fsim_profile_pre_programming_nor`) have none. The capture that a
   shared cut state restores covers the same fields (`fsim_device_restore_program_capture`), so a run from the
   captured cut equals a run from the start.
4. **The state key adds the first instance's values.** `scan_call_checkpoint` passes the flash digest, the
   digest of the values that the first instance returned for every key of the case's models (the workload key
   and, after a preload, the filler key: `scan_first_values_digest`) and the value and presence of the workload
   key. `explore_state_key` (`harness/explore/src/state_set.c`) hashes them together. The second cold mount is
   compared with all of those values, so two states that differ in one of them have different keys.
5. **A continuation is not stopped.** `explore_checkpoint` keeps the choices before the checkpoint of the run
   that first reached a state, and `explore_revisit_state` stops a later run only when its choices before the
   checkpoint differ from the kept ones (`harness/explore/src/case.c`). The runs that share one prefix are
   contiguous in depth-first order and reach the same state, so the kept choices are not replaced while that
   subtree runs, and the tail of the earlier run's subtree is walked in full.
6. **The rest follows.** A violation before the checkpoint is raised before the checkpoint call and is not
   affected. A violation after it is a function of the state, the first values and the tail choices (conditions
   2 to 4). The stopped run's tail has a twin in the earlier run's tail, walked earlier in depth-first order, so
   the first violating run is never inside a stopped subtree. The counts of runs and of violating runs can
   differ with pruning on and off, since a stopped run counts as one run and as no violating run.

Tests. `test_pruning_keeps_the_first_violation_on_the_marker_first_store` and
`test_pruning_keeps_the_clean_outcome_on_the_repair_store`, for each fixed seed, walk the case with pruning off
and on in `tests/harness/explore/test_resolution_against_eager_draws.c`: both walks are complete and agree on the
first violation, its rule and its choices (the repair store has none), and the pruned-run counts are pinned per seed.
Both tests assert that the walk with pruning off and the walk with pruning on are complete. The key's parts are tested by
`test_state_key_depends_on_each_part_of_the_state` (`test_explore_state_set.c`) and by
`test_first_values_in_state_key.c`, which runs the case after a preload twice, once as it is and once with the
filler value of the first instance changed by one bit: equal flash digests and equal workload values, different
keys. The digest's fields are tested by `test_digest_separates_pending_outcomes_and_ignores_counters`
(`test_first_access_resolution.c`), `test_state_digest_covers_the_count_of_mixed_bytes` (`test_mixed_byte.c`),
`test_state_digest_covers_the_base`, `test_state_digest_covers_an_old_value` and
`test_state_digest_covers_the_deviation_count` (`test_erase_resolution.c`) and `test_the_state_digest_covers_the_holds`
(`test_held_reads.c`), all under `tests/harness/flashsim/`. The shared cut state is tested by the
`test_cut_run_gives_the_outcome_of_the_per_run_path_*` tests of `tests/harness/scan/test_deferred_cut.c`. An erase
case is tested with pruning on and off by
`test_erase_case_with_bound_one_reaches_the_same_states_with_and_without_pruning`
(`tests/harness/explore/test_explore_erase_case.c`).

### Claim 3: the walk is contained in the eager per-bit draw

For a program case, every outcome of `W(b, s, m)`, for any `b` and `m`, is an outcome of the eager per-bit
draw of the same case with the same switch `s`. The eager per-bit draw takes no value-change bound: each read
of an unstable bit draws its value. It therefore contains every run of a walk with `b = 2` and runs with more
changes than `b = 2` allows.

Conditions and proof steps:

1. **Each state of a deferred byte is a per-bit pattern.** Unchanged, programmed and mixed set each eligible
   bit to unchanged or to programmed, as the eager per-bit draw sets each bit. Unstable marks every eligible
   bit unstable, which is the per-bit pattern in which every bit is unstable.
2. **A byte-wide read sequence is a per-bit read sequence.** The walk draws one value for each read of an
   unstable byte, and every unstable bit of the byte takes it. A sequence of such values with at most `b`
   changes is one of the sequences of the per-bit draw, in which each unstable bit draws its value at each
   read. The library issues the reads in the same order in both modes.
3. **The settling switch runs as configured on both sides.** The deferred case sets it
   (`scan_set_deferred_switches` in `harness/scan/src/deferred_case.c`), and the eager per-bit case takes it
   from the configuration (`scan_run_torn_program_case` and `scan_sample_cut`).
4. **The rest of the case is the same.** The library, the workload and the oracle do not depend on the mode.
   The completed-unit count comes from the seeded driver, or from the first choice with `units`, in the walk, and
   from the first choice of the draw in the eager mode, from 0 up to the number of units of the request. That range
   holds every count that the walk takes, so the eager run with the walk's count exists.

Tests. `tests/harness/explore/test_walk_against_per_bit_draw_at_flashdb_cut.c` pins one instance at cut 156 of
the FlashDB update (workload seed `0x20261018`, settling program, one mixed byte). The walk with `b = 1` has a
violating run with the choices `{2,0,0,1}` (the byte unstable, reads 0, 0, 1), and the per-bit draw replayed
with the choices `{0,2,0,0,1}` (completed units 0, then the same draws) gives the same rule and details
(`test_per_bit_replay_of_the_walk_violation_gives_the_same_rule_and_details`). The containment is otherwise
argued from the conditions above.

What Claim 3 does not say. It does not say that the walk equals the per-bit draw. For `b >= 1` no eager draw is
bounded by value changes, so the walk is not compared with an eager set, and its equality with one is neither
claimed nor refuted. The per-bit draw has runs that no walk contains: reads with more changes than the bound,
and unstable bits of one byte that read different values. For `b = 0` the per-bit draw has outcomes that the
walk lacks: at the cut above, the walk with `b = 0` is complete with 4 runs, 3 states and no violating run
(`test_walk_without_value_changes_finds_no_violation_at_the_cut`), while the first per-bit sample violates
`cut_partial_value` with the choices `{0,2,0,1,1}`
(`test_per_byte_zero_value_changes_sample_misses_the_per_bit_violation` in `tests/harness/scan/test_scan_sample.c`).
The walk with `b = 1` reaches that violation
(`test_walk_with_one_value_change_reaches_the_violation_at_the_cut`). The eager per-bit draw is a model of its
own, and Claim 1 is the only equality of this section.

### The limits of the claims

| Limit of an exploration | What it does to the claims | Exercised by the differential tests |
|---|---|---|
| One power cut per run | The claims cover one interruption. A second cut during recovery is outside them: the nested recovery case stays in the eager campaign, apart from the clean-cut cases. | no |
| Value changes 0, 1 and 2 | Claim 1 holds for `b = 0`. For `b = 1` and `b = 2` no equivalence is claimed (see Claim 3). The eager per-bit draw has no such bound, and it is a model of its own. | `b = 0` only |
| Mixed bytes: 1 (0 keeps the walk without a mixed outcome) | Claim 1 covers all patterns of a unit of one byte. A unit of several bytes with more than one mixed byte is outside it. | `m = 1` and a one-byte unit |
| Erase deviations: 1, and 2 for the cases that are complete at 1 | Claim 1 is about program cases. An interrupted erase is covered by its base and at most `d` deviating bytes, and it is not compared with the eager torn erase. | no (the differential tests hold no erase case) |
| Runs per case: the argument `max_runs_per_case` of the tool; a case that stops at the limit has `complete` set to `false` | The walk of such a case supports no claim that a violation is absent. | the differential tests set the limit to 65,536 |
| A settling program (`settle`), on or off | The claims are relative to the program rule of the walk. Condition 5 of Claim 1 needs `s = on`; with `s = off`, a program over an unstable bit leaves it unstable, and Claim 1 is not claimed. | `s = on` only |
| Unstable bits of one byte share their value | The eager draw reads each unstable bit separately (row "Unstable read" of [the fault model](fault-model.md)). The walk covers only the runs in which the bits of a byte agree. For a byte with one deferred bit the limit does not apply. | no |
| A mixed byte has no unstable bit | The eager draw lets one bit be programmed and another unstable. The walk does not reach that pattern. | no |
| A byte of an interrupted erase has no mixed pattern | An eager torn erase draws each bit. The walk's outcome for an erased byte is one of two end states, or unstable for the whole byte. | no |
| The library's memory is not part of a checkpoint state | Claim 2, condition 2: the first instance is destroyed before the checkpoint, and the second is built from flash. | through the pruning tests |
| The state key is a 64-bit hash | Two different states with one key would stop a run that is not a duplicate. If the key behaves as a random function, the chance of any collision among `n` states of a case is at most `n(n - 1) / 2^65`: about `4.5e-13` for 4,096 states, `1.2e-10` for 65,536 and `2.7e-8` for 1,000,000. The assumption is not verified. | no |

What a result says. For a program case, the outcomes of the walk are outcomes of the eager per-bit draw
(Claim 3), so a violation of the walk is a behaviour that the eager model also has. A case without a violating run says
that no run of the walk's class violates, and it says nothing about the eager runs outside it (a byte whose
unstable bits read different values, a mixed byte with an unstable bit, a read that changes value more often than
the bound allows). The walk of an interrupted erase is not compared with the eager torn erase, so no containment
is claimed for an erase case.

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
