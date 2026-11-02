# Unstable-Bit Demo

The demo runs the same workload and the same fault model on FlashDB and on the flashkv engine, and
reports what the scan finds for each. It is built on the scan machinery. For seed `0x20261018` and
the `16x4096-prog1` geometry, it runs the default campaign of each target with `scan_run_campaign`.
That campaign covers every cut of each update, and its torn programs are drawn from the seeded
choices, so an unstable bit is one of the draws. The demo then replays the FlashDB torn program at
cut 156 in detail, with its recorded choice sequence `0,2,0,1,1,0,0`.

## What the demo prints

```
seed 0x20261018, geometry 16x4096-prog1, default campaign of each target
flashdb: 54 records, 2 violations
flashdb violation: cut 156 torn_program cut_partial_value
flashdb violation: cut 338 weak_sector confirmed_write_missing
flashkv: 8 records, 0 violations
flashdb cut 156: cut_triggered=1 violation_rule=cut_partial_value details=recovered state is neither complete update state
```

## How to read it

- FlashDB has two violations among its 54 records. Cut 156 is the torn program with one unstable
  bit. Its record is pinned in `tests/regressions/flashdb/test_flashdb_recorded_cuts.c`. Cut 338 is
  the weak-sector case, in which every sector is weak at once. A weak-sector case is a stress case:
  one power cut does not produce that state, so its violation is recorded and is not a library bug.
- flashkv has no violation among its 8 records under the same seed, geometry and fault model. That
  zero is over the cuts of the engine's update in this campaign. It is not a proof that the engine
  keeps every state intact under every fault. The engine's 8 records include its weak-sector case,
  which has no violation.
- The two campaigns differ in size: under this campaign an update has 2 flash operations for the
  engine and 22 for FlashDB, so the sets of cuts are not of the same size.
- The seed fixes the workload, the cuts and the draws, so the counts reproduce on every run.

## Tests

`tests/demo/unstable_bit/test_unstable_bit_compare.c` (CTest `demo.unstable_bit_compare`) pins the
counts of both targets and the two FlashDB violating records, each compared whole with its literal
line. It pins the engine's count of zero violations over its 8 records. The CTest entry
`demo.unstable_bit` checks the cut-156 replay line of the demo program.
