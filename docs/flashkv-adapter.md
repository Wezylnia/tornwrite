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

`flashkv_scan_target` (in `adapters/flashkv/src/scan_target.c`) names the target `flashkv`. It
supports only the comparison geometry, 16 sectors of 4096 bytes read and programmed one byte at a
time, and runs with `build/gcc/tools/run_scan flashkv 16x4096-prog1 <output.jsonl> <seed>`. After a
power cut the scanner destroys the adapter, which writes nothing, and mounts the image with a new one.

## Tests

- `tests/adapters/flashkv/test_flashkv_port.c`: the port's geometry and the devices it refuses.
- `tests/adapters/flashkv/test_flashkv_kv.c`: round trips, a get that does not fit, the NULL adapter,
  the empty value, the key limit, values across `reopen`, recovery after a power cut, a destroy that
  writes nothing, a mount by a new adapter, a refused device, 10,000 seeded operations with a
  `reopen` every 1,000 compared with the reference model after every step and with the erases of
  each sector, the same operations in one session that compacts, and the `NO_SPACE` of a reopen on a
  chain over every sector.
- `tests/adapters/flashkv/test_flashkv_scan.c`: the target name and geometry, and the campaign for
  seed `0x20261018`, whose 8 records it compares whole. It reports no violation: in the weak-sector
  stress row the anchor of the open's snapshot does not read back in the weak first anchor sector,
  and the open appends it again in the erased second one, so the update commits.
