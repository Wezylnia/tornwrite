# Unstable-Bit Demo

The demo replays one torn program that leaves one unstable bit, on the FlashDB target and on the
flashkv engine target. It uses the scan machinery: `scan_replay_case` with the same seed, geometry
and choice sequence on both. Its program is `unstable_bit_demo` (`demo/unstable_bit/src/`).

## The cases

- Seed `0x20261018`, geometry `16x4096-prog1`, choices `0,2,0,1,1,0,0`.
- FlashDB: the recorded case of the scan at cut 156 of its update. The case is pinned in
  `tests/regressions/flashdb/test_flashdb_recorded_cuts.c`.
- flashkv: the same seed, geometry and choices, at the first program operation of its own update.
  The engine's operation at cut 156 is not a program, so the same index does not apply; the first
  program operation of the update is found with `scan_list_program_targets`.

## Output

The program prints one line per target:

```
flashdb cut 156: cut_triggered=1 violation_rule=cut_partial_value details=recovered state is neither complete update state
flashkv cut 40: cut_triggered=0 violation_rule=none details=target operation completed without an interruption; update committed
```

## Reading

The FlashDB replay reproduces the recorded violation. The engine's first program is not torn by this
choice sequence, so the demo does not show the engine recovering from a torn bit. The engine's program
that the same unstable bit tears is not found: finding it is a scan campaign over the engine's program
operations, which the demo does not run.

## Tests

CTest `demo.unstable_bit` checks the FlashDB line of the output.
