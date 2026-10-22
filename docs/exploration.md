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
make, and `on` or `off` for state pruning. The tool prints one summary line:

```text
records=54 runs=1234 pruned_runs=56 violating_runs=2
```

It exits with status zero only when no run violated an oracle rule and the output was written and
closed without error. A case that stops at the run limit has `complete` set to `false` in its
record; the exit status does not depend on it.

Replay one violating record with `replay_exploration`. Its arguments are the library, the geometry,
the seed, the cut index and the value-change bound of the record, and its `choice_sequence`, given as
a comma-separated list or as `@` followed by a file that holds it:

```bash
build/gcc/tools/replay_exploration flashdb 16x4096-prog1 0x20261018 156 2 @choices.txt
```

It prints one line with the same fields as `replay_scan`. The cut of a deferred case is always taken
at a program operation, so `cut_triggered` is always `1`:

```text
cut_triggered=1 violation_rule=cut_partial_value details=... choices_exhausted=0
```

## What an exploration covers

- One case per program operation of the uninterrupted update, cut at that operation.
- The choices of the interrupted unit: the state of each deferred byte at its first access, and the
  value of each unstable byte at each read. The number of value changes is bounded by the argument.
- The completed units of the torn program come from a random driver seeded with the workload seed
  and the operation's offset, as in the eager campaign. They are not explored.
- Runs are depth first. With pruning on, a run that reaches a checkpoint state an earlier run
  reached stops there, unless it continues that state: its choices before the checkpoint equal
  those of the earlier run. A continuation runs to its end. The checkpoint comes after recovery and
  the first state check, before the second cold mount. Pruning keeps the first violation of each
  case, as the unpruned walk finds it.

## What is not covered

- Clean cuts, torn erases, weak-sector cases and the nested recovery case are not explored. They
  stay in the eager campaign (`run_scan`).
- The tree of a case grows with the number of bytes that are accessed after the cut. For the first
  program of the littlefs update on the `256x8` geometry with 16-byte program units, the tree passed
  20 000 runs without completing, so the explorations use the `16x4096-prog1` geometry.
- A case that reaches its run limit is incomplete. Its record says so, and its violations are the
  ones found before the limit.
- The state digest covers the flash state, the deferred and unstable markers, the last read values
  and the value-change count. It does not cover the library's own memory, which is rebuilt by each
  mount.
