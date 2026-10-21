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
is 8 sectors of 256 bytes with 16-byte read and program units. Unknown names exit with an error before the
output file is opened.

The output path is opened in binary write mode and is replaced if it already exists. The seed accepts
C integer syntax, including decimal and `0x` hexadecimal. The process exits successfully only when
the campaign completes without oracle violations and the output file flushes and closes cleanly.

For the one-key update, the scanner first runs it once without a fault and records each flash
operation with the simulator's operation observer. It then tests both clean-cut phases at every
operation index. A torn program is armed only at indices whose recorded operation is a program, and a
torn erase only at indices whose recorded operation is an erase of the sector it names. Every target
is therefore armed on an operation of its own kind, and the summary's `skipped_target_count` stays
zero. The weak-sector case marks all blocks weak with unchanged-bit torn erase choices, remounts the
library, and tests one update. Every interrupted update restarts the library cold: the adapter instance
is destroyed, the flash is reopened, and a new instance mounts the image. Nothing from the interrupted
instance is reused, and the scanner does not call the store's `reopen` operation. The recovered state is
then checked against the before and after reference states.

An update that the library rejects without a power cut stops the campaign with `IO_ERROR`; it is not
recorded as a case.

The campaign also tests a nested recovery interruption: it cuts an update, cuts the first mount
attempt while recovering that update, then reopens and mounts again. The final state must still match
one of the update's atomic before or after states. This is one recovery interruption, not a sweep
over arbitrary recovery depth.

The scan is exhaustive over clean-cut indices and phases for this update. Torn-program and torn-erase
outcomes use one deterministic choice sequence per applicable target; they do not enumerate every
possible partial bit result. Each record's choice sequence is the replay input for that particular
case. The format is documented in [`record-schema.md`](record-schema.md).

## Replaying one case

The `replay_scan` executable runs one case alone, from a record's fields:

```sh
build/gcc/tools/replay_scan flashdb 16x4096-prog1 0x20261018 torn_program 156 0,2,0,1,1,0,0
build/gcc/tools/replay_scan littlefs 16x4096-prog1 0x20261018 weak_sector 49 @choices.txt
```

The arguments are the library, the geometry, the seed, the fault model (`clean_cut`, `torn_program`,
`torn_erase` or `weak_sector`), the cut index, and the record's `choice_sequence` as comma-separated
values (empty for none). A sequence too long for one command-line argument, such as the half a million
choices of a weak-sector case in `16x4096-prog1`, is passed as `@` followed by the path of a file that
holds it. The cut index is the record's `cut_operation_index`, which counts from the start of the
flash. A torn erase finds its sector from the measured update, as the campaign does, and is refused
at an index whose operation is not an erase. A weak-sector case marks every sector weak with the
sequence's first choices, and its index must be the operation where its update starts.

The output has one line: whether the cut happened (always 0 for a weak-sector case, which has no
cut), the violated rule or `none`, the details, and `choices_exhausted`. That last field is 1 when the
case asked for a choice after the sequence's last value. Such a replay is not the recorded case,
because the sequence was shorter than the case needs. The process exits successfully when the case
ran, whatever it found.

The replay runs the same code as the campaign, so a record replays to the same rule and details. The
nested recovery case is not replayable from this command.
