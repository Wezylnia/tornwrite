# Commit and Recovery Protocol

> Status: specification of the guarantees of the `flashkv` engine, of why each holds, and of the
> tests that check it.

The bytes and the steps of the protocol are in [`disk-format.md`](disk-format.md): the records, the
write protocol, the anchors, recovery, the durable decision on open and format. This document states
what those steps guarantee to the application, the reason each guarantee holds, and the tests that show
it. A test named here fails when its guarantee breaks; the tests are in `tests/engine/` unless another
path is given.

## Guarantees

### 1. Durability point

A `fkv_put`, `fkv_delete` or `fkv_transaction_commit` that returns `OK` survives every later cut.

- **Why.** The call returns only after the program call of its COMMIT succeeds (write protocol 2), and
  recovery applies every transaction whose COMMIT it reads with a matching count (recovery 6).
- **Tests.**
  - `test_power_cut.c`: `test_clean_cut_at_each_operation_of_a_put_leaves_before_or_after`,
    `test_clean_cut_at_each_operation_of_a_transaction_leaves_before_or_after`,
    `test_torn_commit_that_reads_valid_is_acknowledged`.
  - `tests/adapters/flashkv/test_flashkv_scan.c`:
    `test_campaign_reports_only_the_weak_sector_stress_violation`, the eager scan of every flash
    operation of an update, with clean and torn cuts and a nested recovery cut.
  - `tests/harness/scan/test_workload_sample.c`:
    `test_workload_sampling_measures_the_workload_and_writes_one_record_per_sample`, random cuts on a
    multi-key workload.

### 2. Atomicity

A transaction is applied whole or not at all; a cut never leaves part of it.

- **Why.** A transaction's records lie in one sector and end with a COMMIT that holds their count.
  Recovery queues a chain transaction's records until its COMMIT and applies them only when the count
  matches. The puts of a snapshot candidate are applied as they are read, and they are removed again when
  the candidate's first COMMIT does not match or the candidate ends without one, so no rejected put stays
  in the store (recovery 6). Recovery discards the records of a transaction at a record of another
  transaction, at a SEAL and at the end of the sector.
- **Tests.** `test_power_cut.c`: `test_torn_put_record_leaves_the_transaction_unacknowledged`,
  `test_torn_commit_that_reads_torn_is_not_acknowledged`. `test_recovery.c`:
  `test_open_discards_puts_without_a_commit`, `test_open_discards_puts_when_a_later_transaction_starts`,
  `test_open_discards_puts_without_a_commit_at_the_end_of_their_sector`,
  `test_open_refuses_a_commit_whose_count_does_not_match`,
  `test_open_takes_the_older_snapshot_when_the_newest_is_rejected_and_keeps_none_of_its_puts`,
  `test_open_takes_the_older_snapshot_when_the_newest_has_no_commit_and_keeps_none_of_its_puts`.

### 3. No ghost value and no resurrected key

After recovery, a key holds only a value that an acknowledged transaction wrote, and a key that an
acknowledged transaction deleted stays deleted.

- **Why.** Recovery starts from the snapshot that the newest valid anchor names, or, in a full scan, from
  the newest acknowledged snapshot. That snapshot holds every live key, and recovery applies the
  acknowledged transactions after it in sequence order (recovery 2 to 5). Older sectors are not applied.
- **Tests.** `test_recovery.c`: `test_open_applies_a_delete_from_a_later_sector`,
  `test_open_applies_sectors_in_sequence_order_not_sector_order`,
  `test_open_ignores_sectors_older_than_the_newest_acknowledged_snapshot`,
  `test_chain_stops_at_a_gap_in_sequence_numbers`, `test_chain_stops_after_a_sector_that_ends_torn`.

### 4. Deterministic recovery

Two opens of the same flash recover the same content, even when the last COMMIT holds unstable bits.

- **Why.** Every open records its reading in a snapshot before it returns, and the anchor of that
  snapshot is appended and read back before the open returns; when it does not read back, the open
  appends it again in the other anchor sector (anchors 2). A later open then starts from the same
  snapshot (durable decision on open). A torn anchor slot is ignored, and an erased sector that the
  newest anchor names makes the open walk from the previous anchor. A switch of anchor sectors never
  erases a valid anchor (anchor sectors). The anchor rules are checked by the TLA+ model
  [`formal/anchor_commit.tla`](../formal/anchor_commit.tla).
- **Tests.** `test_open_snapshot.c`: `test_a_commit_read_valid_then_torn_gives_the_same_content_at_both_opens`,
  `test_open_walks_from_the_newest_anchor_when_an_anchor_slot_is_torn`,
  `test_open_skips_one_anchor_slot_before_its_next_anchor`. `test_anchor_sectors.c`:
  `test_open_falls_back_to_the_previous_anchor_when_the_newest_names_an_erased_sector`,
  `test_switch_erases_the_active_sector_in_place_when_it_holds_no_newest_anchor`,
  `test_anchor_append_whose_slot_does_not_read_back_keeps_the_anchored_sequence`. The second cold
  mount of every scan and sample case.

### 5. Idempotent recovery and recovery progress

A cut during an open leaves the state that open recovered, and repeated cuts during the open's
snapshot neither lose that state nor add erases.

- **Why.** The open's snapshot is a transaction of its own in a new sector. Allocation takes the next
  sector in cyclic order, so the next open erases the sector that the cut open left and reuses it (write
  protocol 4).
- **Tests.** `test_open_snapshot.c`: `test_cut_at_each_write_of_the_open_snapshot_leaves_the_recovered_state`,
  `test_open_cut_at_its_snapshot_erase_recovers_the_state`. `test_power_cut.c`:
  `test_clean_cut_at_each_operation_of_an_open_leaves_the_same_keys`.

### 6. Fresh sectors only

No program call targets a sector that a previous session wrote, and every sector is erased in full
before its header is written.

- **Why.** Each session starts with a snapshot in a newly allocated sector, and allocation erases the
  sector before its header (write protocol 3 and 4). A sector that a cut left half erased is erased
  again at its next use.
- **Tests.** `test_power_cut.c`: `test_sector_left_half_erased_by_a_cut_is_erased_again_before_its_next_use`,
  `test_torn_erase_of_a_fresh_sector_keeps_the_old_header_readable`. `test_recovery.c`:
  `test_open_snapshot_takes_the_next_sector_and_sequence`.

### 7. Format

A cut during `fkv_format` leaves the old state or the empty store.

- **Why.** Format erases the anchor sectors first, then the valid data sectors in ascending sequence
  order, then the other data sectors, and appends the initial anchor last (format). The newest
  acknowledged snapshot is erased last among the valid sectors.
- **Tests.** `test_power_cut.c`: `test_format_cut_at_each_erase_leaves_the_old_state_or_the_empty_store`,
  `test_torn_erase_of_the_snapshot_during_format_opens_empty`. `test_anchor_sectors.c`:
  `test_format_writes_the_initial_anchor_to_the_first_anchor_sector`,
  `test_format_leaves_the_second_anchor_sector_erased`.

### 8. Compaction

A compaction keeps the live state, and a cut during it leaves the state before or after the write
that compacts.

- **Why.** Compaction writes a snapshot of the live entries as a transaction of its own, and the old
  chain stays in use until its COMMIT is written (write protocol 8).
- **Tests.** `test_compaction.c`: `test_cut_at_each_operation_of_a_compaction_reopens_before_or_after`,
  `test_store_reopens_from_the_compaction_snapshot_alone`.

### 9. Failing sectors

A write that meets a failing sector is either redone in other sectors and durable, or returns
`FLASH_ERROR` and closes the store with the acknowledged state intact.

- **Why.** A failing erase moves the allocation on; a failing header or record redoes the whole write
  after a compaction or as a snapshot, so no torn record or sequence gap is left in the live chain (write
  protocol 7). A snapshot whose anchor fails or does not read back is not acknowledged: the write
  returns `FLASH_ERROR` and closes the store (anchors 1 and 2). A write whose failed sectors use up
  the sequence span of the newest anchor does the same before it allocates another sector
  (anchors 4).
- **Tests.** `test_failing_sectors.c`: every test, including
  `test_redo_snapshot_whose_anchor_fails_after_a_failed_sector_is_not_acknowledged`,
  `test_snapshot_whose_anchor_fails_closes_the_store_and_keeps_the_last_acknowledged_put` and
  `test_write_whose_failed_headers_use_up_the_span_closes_the_store_without_an_anchor`.
  `test_failing_port.c`: each operation failing at each of its flash calls.

### 10. Bounded work per call

The flash work of each call is at most what `fkv_worst_case_cost` reports, whatever the history.

- **Why.** A write, a close and an open each write at most one snapshot and its anchor. Recovery reads each anchor slot once and at most two walks of `W + 1` sectors. Only an
  open that finds no snapshot by a walk also reads each data sector once; the anchor model checks that
  flash the engine wrote never leads there (`formal/anchor_commit.tla`, invariant `NoFallback`). The
  derivation is below.
- **Tests.** `test_worst_case_cost.c`: the formulas on five geometries, calls that reach the write,
  close and open costs exactly, and an open of the same full store that does the same work on 16 and
  64 sectors. `test_configured_capacities.c`: the formulas and a write that compacts with capacities
  other than the defaults. `test_recovery.c`: `test_open_reads_each_record_once_and_each_header_once`.
  `test_open_snapshot.c`: `test_open_walk_stops_at_the_span_of_its_anchor` and
  `test_open_walk_stops_after_the_largest_sequence_number`.

### 11. Readers in other tasks

On a store opened with `fkv_open_shared`, a reader task that calls `fkv_get`, the iterator functions
or `fkv_snapshot_take` while the writer works sees the entries before or after each acknowledged
write, never a part of one, and a closed store once a close or a failing write has closed it.

- **Why.** The writer changes the entries and the open flag only while it holds the caller's lock. It
  applies all the operations of a transaction under one hold, after their COMMIT is written, and makes
  no flash call while it holds the lock. A reader holds the lock while it reads the entries, and a
  snapshot is a copy taken under one hold.
- **Tests.** `test_interleaved_readers.c`: a reader by gets, by an iteration and by a snapshot runs
  before each flash call of a write and after each release of the lock, for a put into an empty, a
  partly filled and a full store, a delete, a commit of `FKV_MAX_TRANSACTION_OPERATIONS` operations, a
  put that compacts, a close and a put whose flash fails. `test_shared_store.c`: the holds of the lock
  in each call. `test_snapshot.c`: a snapshot keeps the entries of its take after later writes.

### 12. Regions that a cut may have left unstable

A region that a cut left unstable never decides an acknowledged state, and the engine writes no mark
for such a region, or for a failing sector, to flash.

- **Why.** A torn program or erase leaves bits that can read differently on every read. The engine
  keeps the content of such a region out of every decision without recording where the region is:
  - a verified record is applied from its RAM copy, and flash is not read again
    ([`disk-format.md`](disk-format.md), "Recovery (open)");
  - a sector is erased in full before its header is written, so a sector that a cut left half erased
    is erased again at its next use (guarantee 6);
  - an anchor slot is read back after its program, and the next anchor skips the slot after the last
    slot that is not erased ([`disk-format.md`](disk-format.md), "Anchors", rules 2 and 3);
  - an open that finds an empty active sector of a time series erases it and programs its header
    again before any record goes into it ([`disk-format.md`](disk-format.md), "Time-series store",
    "Power cuts").

  A sector whose erase or program fails is retired in RAM for the session: allocation takes another
  sector, and the write is redone elsewhere (guarantee 9). The retirement is not written, because a
  mark in a failing region can itself be torn and read two ways at the next open. After a reopen, the
  sector fails again at its next erase or program and is retired again, at the cost of one erase or
  program per failing sector and session.
- **Tests.** `test_recovery.c`: `test_open_reads_each_record_once_and_each_header_once`.
  `test_power_cut.c`: the tests of guarantee 6. `test_open_snapshot.c`:
  `test_open_skips_one_anchor_slot_before_its_next_anchor`. `test_anchor_sectors.c`:
  `test_open_whose_anchor_does_not_read_back_anchors_in_the_other_sector`. `test_series_append.c`:
  `test_series_open_erases_and_reprograms_an_empty_active_sector`. `test_failing_sectors.c`:
  `test_failed_sector_is_skipped_for_the_rest_of_the_session`.

## Worst-case cost

`fkv_worst_case_cost` reports the most erases, program calls, program bytes, read calls and read
bytes of one write, one close, one open that recovers by a walk and one open on any flash content,
for calls in which no flash call fails.

### Symbols

| Symbol | Meaning |
|---|---|
| `u` | program unit |
| `R(x)` | `x` rounded up to `u` |
| `H` | `R(16)`, the sector header slot |
| `E` | `FKV_ENTRY_MAX_BYTES`, the largest entry of an operations record: 84 bytes |
| `G` | `12 + u - 1`, the bound of one operations record header, as `fkv_operations_bytes_max` takes it |
| `Q` | `⌈K / T⌉`, the most operations records of a snapshot of `K` keys (`fkv_operations_max_records`) |
| `C` | `R(16)`, the COMMIT slot |
| `S` | `R(12)`, the SEAL slot and the smallest record slot |
| `A` | `R(12)`, the anchor slot |
| `K` | `FKV_MAX_KEYS` |
| `T` | `FKV_MAX_TRANSACTION_OPERATIONS` |
| `N` | sector count |
| `D` | data pool: `N - 2` sectors |
| `L` | chain limit (disk format, "Geometry validation") |
| `W` | sequence span: `min(2L + 2, D - 1)` |
| `B` | sector size |
| `r` | reserve: 1 when `H + (K + T)·E + (Q + 1)·G + 2·C <= B`, and 2 otherwise |

### Formulas

| Cost | Erases | Programs | Program bytes | Reads | Read bytes |
|---|---|---|---|---|---|
| write | `r + 1` | `r + Q + 4` | `r·H + (K + T)·E + (Q + 1)·G + 2·C + A` | 1 | `A` |
| close | `r + 1` | `r + Q + 3` | `r·H + K·E + Q·G + C + S + A` | 1 | `A` |
| open | 3 | `Q + 4` | `H + K·E + Q·G + C + 2·A` | `2·⌊B / A⌋ + 2·(W + 1)·(1 + 2·⌈(B − H) / S⌉) + 2` | `2·A·⌊B / A⌋ + 2·(W + 1)·B + 2·A` |
| open on any content | 3 | `Q + 4` | `H + K·E + Q·G + C + 2·A` | open reads `+ D·(1 + 2·⌈(B − H) / S⌉)` | open read bytes `+ D·B` |

### Derivation

1. **The write.** The most expensive write compacts, or is the first write after a format: it
   allocates a snapshot sector (one erase, one header program of `H` bytes), writes the snapshot's
   operations records, at most `Q` of them, and a COMMIT, appends the snapshot's anchor, then writes
   the transaction, one operations record of at most `T` entries, and a COMMIT. The one anchor sector switch of the call is the extra erase. The anchor is
   read back by one call of `A` bytes. With a reserve of 1 the transaction fits in the snapshot's sector; with a reserve of 2 it may
   take one more sector, one more erase and header. A write never writes two snapshots (write protocol
   8), and it reads nothing, since the entries are in RAM.
2. **The close.** The same snapshot and its anchor, then the SEAL of `S` bytes, in the snapshot's sector
   or, with a reserve of 2, in one more.
3. **The open's writes.** One snapshot in one sector, its header, at most `Q` operations records and its COMMIT,
   with the snapshot's anchor and one anchor sector switch. When that anchor does not read back, the
   open switches the anchor sector once more and programs the anchor again (anchors 2): three erases
   and `Q + 4` programs.
4. **The open's reads.** Recovery reads every slot of both anchor sectors, `2·⌊B / A⌋` calls of `A`
   bytes. Each data sector that a walk or the full scan reads costs at most its header, 16 bytes, then
   its record slots, at most `⌈(B − H) / S⌉` of them, each in two read calls, from its first record slot
   to its end: `1 + 2·⌈(B − H) / S⌉` calls and `B` bytes. A walk reads at most `W + 1` sectors
   (recovery 2 of the disk format), and an open walks from two anchors at most. An open on any content
   may also scan the `D` data sectors once each. The read-backs of the open's two anchor programs add
   two calls of `A` bytes. Both bounds depend only on the geometry.
5. **Failing sectors.** Each sector that fails during a call adds at most the write cost to that call. A
   failing erase or header program wastes at most an erase and a header; a failing record wastes at most
   the attempt in which it fails, itself at most one write, and the redo is the call's own cost.

### Values

With the default capacities (`K` = 32, `T` = 8, keys of 16 bytes, values of 64 bytes) and a program
unit of 1:

| Geometry | Reserve | Write | Close | Open writes | Open reads | Open reads on any content |
|---|---|---|---|---|---|---|
| 16 × 4096 | 1 | 2 erases, 9 programs, 3480 bytes | 2 erases, 8 programs, 2792 bytes | 3 erases, 8 programs, 2792 bytes | 15666 calls, 98320 bytes | 25200 calls, 155664 bytes |
| 64 × 4096 | 1 | 2 erases, 9 programs, 3480 bytes | 2 erases, 8 programs, 2792 bytes | 3 erases, 8 programs, 2792 bytes | 15666 calls, 98320 bytes | 57888 calls, 352272 bytes |
| 8 × 4096 | 1 | 2 erases, 9 programs, 3480 bytes | 2 erases, 8 programs, 2792 bytes | 3 erases, 8 programs, 2792 bytes | 8856 calls, 57360 bytes | 12942 calls, 81936 bytes |
| 5 × 4096 | 1 | 2 erases, 9 programs, 3480 bytes | 2 erases, 8 programs, 2792 bytes | 3 erases, 8 programs, 2792 bytes | 4770 calls, 32784 bytes | 6813 calls, 45072 bytes |
| 7 × 2976 | 2 | 3 erases, 10 programs, 3496 bytes | 3 erases, 9 programs, 2808 bytes | 3 erases, 8 programs, 2792 bytes | 5448 calls, 35736 bytes | 7923 calls, 50616 bytes |

The open's reads on 64 sectors equal those on 16: both have a chain limit of 4 and a span of 10.

The write and the close also read their anchor back: 1 call and 12 bytes on each geometry. The
5-sector geometry is accepted for 4096-byte sectors, whose data pool of 3 sectors is more than twice
the chain limit of 1; its span is `min(4, 2) = 2`. For 2976-byte sectors the reserve is 2, and the 5-sector device is refused: its
chain limit of 0 is below the reserve. The 7-sector device is the smallest one that holds a reserve of 2
(see the geometry rules of the format).

The time of a call on a chip is its erases times the chip's erase time per sector, plus its program
bytes times the program time per byte, plus its read bytes times the read time per byte.

### Times on the boards

The store of a board has 64 sectors, the most that `FKV_MAX_SECTORS` allows by default. The store's data
pool is then 62 sectors, and its two anchor sectors are the last two. `tests/engine/test_board_worst_case_time.c`
derives these times from the boards' timing and asserts them; a change to a formula moves them. The
nRF52 has a program unit of 4 bytes, which pads each operations record header up to the unit: its
write programs 3495 bytes, and its close and open 2804 bytes.

| Board | Write | Close | Open | Open on any content |
|---|---|---|---|---|
| nRF52: erase 85,000,000 ns per sector, program 10,250 ns per byte, read 0 ns per byte | 205,823,750 ns | 198,741,000 ns | 283,741,000 ns | 283,741,000 ns |
| ESP32: erase 400,000,000 ns per sector, program 11,719 ns per byte, read 160 ns per byte | 840,784,040 ns | 832,721,368 ns | 1,248,450,648 ns | 1,289,082,968 ns |

The ESP32 part has pages of 256 bytes, and the port splits a program at each page boundary. The timing
model charges per byte, so the split adds no time here. A chip whose page program has its own setup time
adds that time per page to these figures.

### Configuration

The capacities of `flashkv/config.h` set the latency budget. Each may be redefined before the header
is included:
- `FKV_MAX_KEYS`, `FKV_MAX_KEY_BYTES`, `FKV_MAX_VALUE_BYTES` and `FKV_MAX_TRANSACTION_OPERATIONS`
  set `K`, `E` and `T`, and so the write, close and open costs;
- `FKV_MAX_CHAIN_SECTORS` sets how often a write compacts, against the sectors that an open reads:
  the span `W = min(2L + 2, D - 1)` bounds each walk.

An application calls `fkv_worst_case_cost` on its port and multiplies the costs by its chip's times
to check them against its budget. `tests/engine/test_configured_capacities.c` builds the engine with
8 keys of up to 8 bytes, values of up to 16 bytes, transactions of 2 operations and a chain limit
of 2: a write then costs 2 erases, 14 programs and 420 bytes, and a close 2 erases, 12 programs and
344 bytes. On 512-byte sectors an open costs 3 erases, 12 programs, 344 bytes, 1106 read calls and
7176 read bytes, or 1616 read calls and 10248 read bytes on any content. A write that compacts at the chain limit costs 1 erase, 14 programs and 420 bytes, the write
cost but for the erase of an anchor sector switch.
