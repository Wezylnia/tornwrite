# LevelX NOR Adapter

The adapter runs the NOR flash manager of LevelX 6.5.2 (`common/src/lx_nor_flash_*.c`) on a simulated
NOR flash (`flashsim`) and exposes it through the common `kvapi` interface. The library sources are the
pinned submodule in `third_party/levelx` and are compiled unmodified; the release and license are
recorded in [`third-party.md`](third-party.md).

LevelX is a flash translation layer, not a key-value store. It maps logical sectors of 512 bytes to
physical sectors, writes a sector by programming a free physical sector and marking the old one
obsolete, and reclaims a block when few free sectors remain. The adapter makes each key one logical
sector.

## Build on the host

LevelX is compiled in its standalone mode (`LX_STANDALONE_ENABLE`), without ThreadX, as the
`levelx_vendor` target in `cmake/third-party.cmake`:

| Setting | Effect |
|---|---|
| `LX_STANDALONE_ENABLE` | The library includes the C standard headers in place of the ThreadX headers and takes no mutex. |
| `LX_NOR_ENABLE_CONTROL_BLOCK_FOR_DRIVER_INTERFACE` | Every driver call receives the library's control block, so the flash driver reaches its state through the block's driver information pointer. The adapter keeps no static binding, and several adapters can be alive in one process. |
| `LX_NOR_DISABLE_EXTENDED_CACHE` | The extended sector cache is off: its code stores host pointers in 32-bit words. The mapping cache stays on. |
| `adapters/levelx/config/levelx_types.h`, included before every file | Defines `VOID` and the ThreadX type names, with `ULONG` as an unsigned 32-bit integer. Without it the library names `ULONG` `unsigned long`, 64 bits on a 64-bit host, and stores flash words of that width. |
| `-fno-sanitize=shift-base`, on the target's objects, in the sanitizer builds | `lx_nor_flash_open_extended.c` shifts 1 left by 31 places for a block of 31 physical sectors, which is the block of a 16384-byte sector. The other sanitizer checks stay on. |

The library's simulator driver (`lx_nor_flash_simulator.c`) and its `lx_nor_flash_initialize` are not
compiled or called. `lx_nor_flash_initialize` clears the list of open instances that the library
keeps in globals, which would unlink an instance that another adapter has open. The list is zero at
program start, and opening and closing an instance link and unlink it.

## Flash driver

`levelx_flash_driver_initialize` (`adapters/levelx/src/flash_driver.c`) fills the control block: the
number of blocks (one per flash sector), the words per block, the four driver calls and the sector
buffer. A block is one flash sector. LevelX addresses flash by host pointer, so the driver sets the
block's base address to a token, `0x10000000`, that LevelX adds word offsets to and that is never
dereferenced. The driver turns a pointer back into a byte offset and refuses a pointer below the base,
a transfer of more than one logical sector and a range off the device.

| Driver call | Behaviour |
|---|---|
| read | `fsim_read` of the words, decoded from little-endian bytes. |
| write | The words are encoded to little-endian bytes, then `fsim_program`. |
| block erase | `fsim_erase_sector` of the block. |
| block erased verify | Reads the block one logical sector at a time and fails on a byte that is not `0xFF`. |

Every call returns `LX_ERROR` for a range off the device and for any refusal of the simulator, a
power cut included. Words are encoded and decoded explicitly, never by copying memory, so the image
is the same on every host. The driver does not set the optional system-error call.

## Keys and values

A key is four bytes, read as a little-endian number, and names one logical sector. LevelX keeps a
logical sector number in 29 bits (`LX_NOR_LOGICAL_SECTOR_MASK` is `0x1FFFFFFF`; the two bits above
mark a mapping as superseded and as not valid) and reserves the all-ones number, so a key above
`0x1FFFFFFE` is `INVALID_ARGUMENT`, as is a key of another length. LevelX numbers are sparse: any
number below the limit maps without a table of that size.

A logical sector is 512 bytes: a four-byte little-endian length, the value, and `0xFF` bytes to the
end. A value holds 1 to 508 bytes (`LEVELX_KV_MAX_VALUE_BYTES`); the empty value and a longer one are
`INVALID_ARGUMENT`.

| Operation | Behaviour |
|---|---|
| `levelx_kv_format` | Erases every flash sector, then opens LevelX on the erased flash. The open formats an erased flash: it writes the free-sector mask and the erase count of each block. |
| `levelx_kv_mount` | `lx_nor_flash_open_extended` on the flash as it is, after closing an open instance. The open finishes an interrupted block erase and an interrupted sector write. A refusal is `LIBRARY_ERROR`. |
| `levelx_kv_destroy` | Closes LevelX, which unlinks the instance from the library's list and touches no flash, and frees the adapter. Accepts NULL. |
| `put` | `lx_nor_flash_sector_write`. LevelX reclaims a block at the start of a write when the free physical sectors are at most one block's worth, so a put can erase. A flash with no free sector for the write is `NO_SPACE`. |
| `get` | The library's own search for the sector (`_lx_nor_flash_logical_sector_find`), then `lx_nor_flash_sector_read`. The search comes first because `lx_nor_flash_sector_read` of a logical sector that has no mapping allocates a physical sector, writes a mapping and returns erased bytes, which would write to flash on a get of an absent key. An unmapped sector is `NOT_FOUND`. A stored length of zero or above 508 is `IO_ERROR`. A value that does not fit the output is `BUFFER_TOO_SMALL` and leaves the outputs unchanged. |
| `remove` | The same search, then `lx_nor_flash_sector_release`. An unmapped sector is `NOT_FOUND`. A release marks the physical sector obsolete and frees no space until its block is reclaimed, which needs free sectors outside that block; a full store stays full after a remove. |
| `sync` | Returns OK: LevelX writes each sector before its call returns. |
| `reopen` | Clears a power cut on the device and mounts again. |
| `maintenance.collect` | `lx_nor_flash_defragment`: it calls the library's block reclaim, at most once per block of the flash, while an obsolete physical sector remains. A reclaim copies the live sectors of one block to free sectors and erases the block. A call on a store with no obsolete sector erases nothing. The store has no transaction or snapshot members. |

A library call that ran while the device was interrupted is `IO_ERROR`, whatever the library
returned: LevelX ignores some driver failures (the reclaim inside a write, and the search on a failed
read). Every store callback returns `INVALID_ARGUMENT` for a NULL adapter. The adapter keeps no global
state.

### Geometry

`levelx_kv_create` refuses a device unless:

- the read and program units divide 4 bytes, because LevelX moves 32-bit words;
- the sector size is a multiple of 4 bytes and at least 1536 bytes, which is three logical sectors:
  one is the block header and two hold data;
- the flash has at least two sectors.

A block of 4096 bytes holds 7 logical sectors, one of 16384 bytes holds 31, and one of 131072 bytes
holds 253, because the header of a block with that many sectors takes three. A flash holds the
logical sectors of its blocks: 112 on the 16 sectors of 4096 bytes. A put of the 113th key returns
`NO_SPACE`.

## Tests

`tests/adapters/levelx/test_levelx_kv.c`:

- Contract: the round trip, a replacement, a get that does not fit, a NULL buffer with zero capacity,
  and the NULL adapter and NULL arguments.
- Limits: the key at 0, 1 and `0x1FFFFFFE`, the refused numbers `0x1FFFFFFF`, `0x20000000` and
  `0xFFFFFFFF`, and the value at 0, 1, 507, 508 and 509 bytes.
- Persistence: values across `reopen`, across a new adapter on the same flash, and on a flash
  written by an earlier adapter.
- Power cuts: a replacing put is 9 flash operations; a cut before the first leaves the old value and a
  cut before the last the new one; a mount or a format that is cut returns `LIBRARY_ERROR`; calls
  on an interrupted device return `IO_ERROR`; an absent get and an absent remove leave the image
  unchanged; a stored length of zero returns `IO_ERROR`.
- Space and collection: a full store returns `NO_SPACE` and a remove does not free space; after 16
  puts of one key, `collect` erases three blocks, which the erase counts of all 16 sectors show, and
  keeps the last value; a clean store erases nothing.
- Geometry: the limits of `levelx_kv_create` on both sides of each, the format that erases earlier
  content, and the smallest flash, which holds four keys.
- Workloads: the seeded workload against the reference model after every step, with three seeds on
  4096-byte sectors programmed one byte at a time and three on 4-byte units. Every workload erases,
  which the test asserts as an exact count through the simulator's erase counts, and meets a get and a
  delete of an absent key, which it asserts as exact counts.

`tests/adapters/levelx/test_levelx_scan.c`: the target's name; the four layouts it accepts and six
neighbours it refuses; the store's key mapping; the plain campaign on 16 sectors of 4096 bytes
with 1-byte and 4-byte program units, with its counts and violation records; the uncut update after
103 and after 104 filler puts; the erase and collection plans of three layouts; and the first erase on
7 sectors of 131072 bytes, after 1517 filler puts.

## Scan target

`levelx_scan_target` (name `levelx`, module in `src/scan_target.c`) runs this adapter for the scan
campaign on four layouts, `16x4096-prog1`, `16x4096-prog4`, `4x16384-prog1` and `7x131072-prog1`, and
is run with `build/gcc/tools/run_scan levelx <layout> <output.jsonl> <seed>`. The layouts read single
bytes. `8x256-prog16` is no layout of the target: its block is below three logical sectors, so
`levelx_kv_create` refuses it, and so does `supports_geometry`.

The campaign's keys are random 32-bit ids, so the target's store keeps the low 29 bits of each key
as the number of the logical sector: it clears the top three bits of the key's last byte before it
calls the adapter. Two campaign keys that differ only in those bits name the same sector. A key whose
low 29 bits are all ones is the sector number that LevelX reserves, and the store refuses it with
`INVALID_ARGUMENT`. The store's sync, reopen and maintenance members are the adapter's.

### What the campaign applies

Every case applies the rules of its row of the table in [`scan-campaign.md`](scan-campaign.md). The
plain campaign of the key replacement has 9 flash operations, of which 6 are programs: two reads
and a write of the free-sector word, the write of the sector, the read of the old mapping word and
four writes of mapping words. It has 18 clean cuts, 6 torn programs, 1 weak-sector case and 1
nested-recovery case, 26 records (`tests/adapters/levelx/test_levelx_scan.c`).

The weak-sector case is a stress case of its own. On every layout its record is
`store_error_during_check` ("oracle could not compare weak-sector result"), the one violation of
the campaign on byte-programmed flash. It is not counted as a defect of the library. On 4-byte
program units the campaign has a second violation: the torn program of the last operation,
the write that clears the valid bit of the old mapping word, leaves unstable bits in a word, and the
two cold mounts read it differently (`mount_divergence`). The test pins that record.

### Preload

The preload plans follow from the logical sectors of the layout. The flash holds the logical sectors
of its blocks, the update's own key takes one, and LevelX reclaims a block when at most one block's
worth of physical sectors is free, so the erase plan is the number of logical sectors, less one,
less the sectors of one block:

| Layout | Logical sectors | Erase plan, filler puts |
|---|---:|---:|
| `16x4096-prog1`, `16x4096-prog4` | 112 | 104 |
| `4x16384-prog1` | 124 | 92 |
| `7x131072-prog1` | 1771 | 1517 |

The collection plan equals the erase plan on every layout: the block that LevelX reclaims holds only
obsolete sectors, but their bytes are programmed, so its erase is a collection. After 103 filler
puts on `16x4096-prog1` the update has 18 operations and no erase; after 104 it has 34 and one erase,
the operation at index 21, of the sector at byte 4096, which held programmed bytes
(`tests/adapters/levelx/test_levelx_scan.c`).
