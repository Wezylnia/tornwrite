# flashkv Adapter

The adapter runs the project's own storage engine, `flashkv`, on a simulated NOR flash (`flashsim`)
and exposes it through the common `kvapi` interface. The engine reaches the flash only through its
flash port (`engine/include/flashkv/flash_port.h`); `flashkv_port_from_device` binds that port to a
`flashsim` device, so the engine itself does not know the simulator. The disk format and the
recovery protocol are in [`disk-format.md`](disk-format.md).

## Geometry

The device must read single bytes, because the engine reads byte ranges at any offset. `format` and
`mount` return `FLASHKV_KV_STATUS_ENGINE_ERROR` for a geometry the engine refuses; the rules are in
the "Geometry validation" section of `disk-format.md`. The adapter allocates its engine store on the
heap once, at `flashkv_kv_create`; the engine itself allocates nothing.

## Operations

| Operation | Behaviour |
|---|---|
| `flashkv_kv_format` | `fkv_format`: erases every sector and opens an empty store. |
| `flashkv_kv_mount` | `fkv_open`: recovers the store on the flash, which may write a snapshot. |
| `flashkv_kv_destroy` | Frees the adapter without `fkv_close`: no seal is written and the flash is not touched, as after a power cut. |
| `put` | `fkv_put`. A value of zero length is `INVALID_ARGUMENT` and writes nothing. |
| `get` | `fkv_get`, which reads the value from RAM, not from flash. The length is set only on success, so `BUFFER_TOO_SMALL` leaves the outputs unchanged. |
| `remove` | `fkv_delete`; `NOT_FOUND` for an absent key. |
| `sync` | Returns OK at once: every engine write completes before its call returns. |
| `reopen` | Clears a power cut on the device, then `fkv_open` without `fkv_close`. |
| `maintenance.collect` | Absent (NULL): the engine has no explicit collection, because its compaction runs inside a write. |
| `maintenance.transaction_begin`, `transaction_put`, `transaction_remove`, `transaction_commit`, `transaction_abort` | `fkv_transaction_begin`, `fkv_transaction_put`, `fkv_transaction_delete`, `fkv_transaction_commit` and `fkv_transaction_abort`. Nothing is written before the commit, whose flash work is one operation per queued operation and one for the commit record; an abort writes nothing. A call in the wrong transaction state is `INVALID_ARGUMENT`; an operation that the transaction cannot hold (`FKV_MAX_TRANSACTION_OPERATIONS`) and a commit that would take the store beyond `FKV_MAX_KEYS` are `NO_SPACE`, and after the commit the transaction stays open. A value of zero length is `INVALID_ARGUMENT`. |
| `maintenance.snapshot_take`, `snapshot_get` | `fkv_snapshot_take` into the one snapshot that the adapter holds, which replaces the previous one and costs no flash operation, and `fkv_snapshot_get` on it, with the length set only on success. An adapter that holds none answers as for an empty store. `reopen`, `flashkv_kv_mount` and `flashkv_kv_format` discard the snapshot. |

Engine results map to the common statuses as follows: `FKV_CAPACITY` (a key beyond `FKV_MAX_KEYS`)
and `FKV_NO_SPACE` are `NO_SPACE`; `FKV_FLASH_ERROR`, and `FKV_NOT_OPEN` for a store that a flash
error closed, are `IO_ERROR`. Every store callback returns `INVALID_ARGUMENT` for a NULL adapter.

## Space

Within a session, a write that needs a sector when the live chain is at its limit, 4 sectors in the
comparison geometry, first compacts the chain into a snapshot sector (write protocol 8 of
`disk-format.md`), so a session never runs out of sectors. Allocation takes the sectors in cyclic
order, so the erases spread over every sector. `NO_SPACE` comes from the key limit, from exhausted
sequence or transaction numbers, and from an open whose snapshot finds no free sector, which only a
flash image that the engine did not write leaves.

## Scan target

`flashkv_scan_target` (in `adapters/flashkv/src/scan_target.c`) names the target `flashkv`. It supports
two layouts, each read and programmed one byte at a time: the comparison geometry, 16 sectors of 4096
bytes, and the 128-Kbyte layout of the STM32F407 board, 7 sectors of 131,072 bytes. They run with
`build/gcc/tools/run_scan flashkv 16x4096-prog1 <output.jsonl> <seed>` and
`build/gcc/tools/run_scan flashkv 7x131072-prog1 <output.jsonl> <seed>`.

### Smallest accepted geometry

`validate_port` (`engine/src/store.c`) refuses a port whose chain limit is below its reserve. The three
quantities that decide it come from `engine/src/sector_allocation.c`:

- The 2 anchor sectors (`FKV_ANCHOR_SECTOR_COUNT`) hold no data, so the data pool is `sector_count - 2`
  sectors (`sector_allocation_data_sector_count`).
- The reserve is 1 when the sector header, a full snapshot and the largest transaction fit in one sector,
  and 2 otherwise (`sector_allocation_reserve`).
- The chain limit is the least of `FKV_MAX_CHAIN_SECTORS` (4), the data pool less 1 less the reserve, and
  the data pool halved and rounded up, less 1 (`sector_allocation_chain_limit`).

At 16,384-byte sectors the reserve is 1, so the smallest accepted sector count is 5. With 4 sectors the data
pool is 2 sectors, the chain limit is 0, and the port is refused. With 5 sectors the data pool is 3 sectors,
the chain limit is 1, and the port is accepted. `test_smallest_accepted_sector_count_at_16k_sectors_is_five`
in `tests/engine/test_store.c` pins both counts, the reserve of 1, and the chain limits 0 and 1.

The scan target does not list the 16-Kbyte layout of the board, 4 sectors of 16,384 bytes, because it is below
that minimum. `test_scan_target_supports_the_comparison_and_the_128k_layouts` in
`tests/adapters/flashkv/test_flashkv_scan.c` asserts that refusal beside the acceptance of 7 sectors of
131,072 bytes. After a power cut the scanner destroys the adapter, which writes nothing, and mounts the image
with a new one.

## Tests

- `tests/adapters/flashkv/test_flashkv_port.c`: the port's geometry and the devices it refuses.
- `tests/adapters/flashkv/test_flashkv_kv.c`: round trips, a get that does not fit, the NULL adapter,
  the empty value, the key limit, values across `reopen`, recovery after a power cut, a destroy that
  writes nothing, a mount by a new adapter, a refused device, 10,000 seeded operations with a
  `reopen` every 1,000 compared with the reference model after every step and with the erases of
  each sector, the same operations in one session that compacts, and the `NO_SPACE` of a reopen on a
  chain over every sector.
- `tests/adapters/flashkv/test_flashkv_maintenance.c`: the maintenance table (transactions with
  cancellation, and snapshots): the commit's flash work, the abort that writes nothing, the wrong
  transaction states, the argument checks, the operation and key limits, a commit that a power cut
  stops, the snapshot's content at its take, and its discard by `reopen`, `mount` and `format`.
- `tests/adapters/flashkv/test_flashkv_scan.c`: the target name and its two geometries, and the campaign
  for seed `0x20261018` on each of them, whose 8 records it compares whole. Neither reports a violation.
  On the comparison geometry, in the weak-sector stress row the anchor of the open's snapshot does not
  read back in the weak first anchor sector, and the open appends it again in the erased second one, so
  the update commits. On the 128-Kbyte layout the 8 rows keep the same cases at operations 22 and 23,
  because the format takes 14 operations there; its weak-sector row is at operation 21,891, where the
  open has read the 21,845 anchor slots of a 131,072-byte sector.
