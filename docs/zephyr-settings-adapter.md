# Zephyr Settings Adapter

The adapter runs the settings subsystem of Zephyr v4.4.2 over its flash circular buffer backend
(`subsys/settings/src/settings_fcb.c` and `subsys/fs/fcb`) on a simulated NOR flash (`flashsim`), and
exposes it through the common `kvapi` interface. The library sources are the pinned submodule in
`third_party/zephyr` and are compiled unmodified; the release and license are recorded in
[`third-party.md`](third-party.md).

## Build on the host

The settings sources are compiled outside Zephyr's build system. The Zephyr headers that they include,
other than the ones in the pinned tree, come from `adapters/zephyr_settings/compat`, which is searched
before Zephyr's own include directory:

| Header | What it provides |
|---|---|
| `zephyr/kernel.h` | `struct k_mutex` and its calls. The host runs the store from one thread; the mutex counts how often it is held and asserts that every unlock matches a lock. |
| `zephyr/device.h` | The `struct device` declaration. |
| `zephyr/drivers/flash.h` | `struct flash_parameters` and `flash_get_parameters`, renamed `zephyr_settings_flash_get_parameters`. |
| `zephyr/storage/flash_map.h` | The flash-area interface, with each function renamed under `zephyr_settings_flash_`, and `PARTITION_ID`, which names the single host partition 0. |
| `zephyr/logging/log.h` | The logging macros; the messages are discarded. |
| `zephyr/sys/util.h` and `zephyr/sys/util_macro.h` | `MIN`, `MAX`, `BIT`, `CONTAINER_OF` and `IS_ENABLED`. |
| `zephyr/sys/__assert.h` | The assertion macros, mapped to `assert`. |
| `zephyr/sys/iterable_sections.h` | `STRUCT_SECTION_FOREACH`. The host build has no section of static handlers, so the loop visits nothing. |
| `zephyr/devicetree.h` | `DT_HAS_CHOSEN`, always 0: the host build has no devicetree. |
| `zephyr/toolchain.h` and `zephyr/types.h` | `__packed`, `__weak`, `BUILD_ASSERT` and the fixed-width integer types. |

The vendor target defines `CONFIG_SETTINGS_FCB_NUM_AREAS=1` and `CONFIG_SETTINGS_FCB_MAGIC=0x5E7F3C0D`
(`cmake/third-party.cmake`). No other Kconfig option is defined, so the subsystem builds with its
defaults.

## Flash driver

`settings_flash_device_init` fills a `struct device` for a `flashsim` device
(`adapters/zephyr_settings/src/settings_flash.c`). The subsystem sees one flash area, number 0, that
covers the whole device. The write block is the program unit, and the erased value is `0xFF`. The
device must read single bytes, because the backend reads records at any offset.

`flash_area_read` and `flash_area_write` map to `fsim_read` and `fsim_program` after a range check.
`flash_area_flatten` erases every sector of its range and refuses a range that does not start and end
on a sector boundary. A range off the device is `-EINVAL`, and a refused simulator operation, a power
cut included, is `-EIO`.

The flash driver keeps one static binding to its bound device, because the subsystem opens its flash
areas through `flash_area_open`, which takes no context pointer. A second `zephyr_settings_kv_create`
while one adapter is alive returns `BUSY`. The subsystem also keeps its store in its own globals
(`settings_load_srcs` and `settings_save_dst`), so one live adapter owns them.

## Keys and values

A key is four bytes. The subsystem stores each key under the name `kv/` followed by its eight hex
digits, two per byte in key byte order, in lowercase. The mapping is one to one. A key of another
length, or a NULL key, is `INVALID_ARGUMENT`. A value holds 1 to 256 bytes
(`ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES`); an empty value and a longer value are `INVALID_ARGUMENT`, and
no record is written for either.

| Operation | Behaviour |
|---|---|
| `zephyr_settings_kv_format` | Erases every sector with `fsim_erase_sector`, then mounts. A refused erase is `LIBRARY_ERROR`. |
| `zephyr_settings_kv_mount` | Gives the backend one sector table entry per flash sector and the magic, then calls `settings_fcb_src`, `settings_fcb_dst` and `settings_mount_fcb_backend`. It then loads every live key into the copy (see [Loaded copy](#loaded-copy)). A mount first releases the copy it holds. |
| `zephyr_settings_kv_destroy` | Resets the subsystem's globals, frees the copy, releases the binding and frees the adapter. It touches no flash. |
| `put` | Reserves room in the copy, appends a record with `settings_save_one`, and updates the copy only when the append succeeds. When the active sector is full, the backend compacts (below). The backend returns `-EINVAL` for every failure of the append, so a device that is not cut reports `NO_SPACE`; a device cut during the append reports `IO_ERROR`, as does any other failure. A copy that cannot grow reports `NO_MEMORY` before the append. |
| `get` | Answers from the copy, and runs no flash operation. A value that does not fit is `BUFFER_TOO_SMALL` and leaves the outputs unchanged. |
| `remove` | Answers from the copy: an absent key is `NOT_FOUND` with no write. A present key gets a deletion record from `settings_delete`, and the copy drops the key only when the deletion succeeds. |
| `sync` | Returns OK for a store: the backend writes each record before its call returns. |
| `reopen` | Clears a power cut on the device, then mounts again, which reloads the copy from the flash. |

Before the first successful mount, `put`, `get` and `remove` return `IO_ERROR`.

## Loaded copy

A mount loads the live keys of the store into a copy in the adapter, with one `settings_load_subtree_direct` call that visits every live record. The copy is a host allocation that grows by doubling, and a lookup is a linear search of its entries.

- The copy is changed only after a successful write. A power cut therefore leaves the copy as the last successful call left it, and the next reopen loads what the flash holds. A cut can leave a record written while its `put` reports `IO_ERROR`, and the reopen then loads that record.
- The library reports no failed read during a load: a read that a power cut refuses ends the walk without an error. A mount therefore checks the device after the load, and a power cut that interrupts the load fails the mount with `LIBRARY_ERROR`, leaving the copy unloaded.
- A store whose mount has not succeeded refuses `put`, `get` and `remove` with `IO_ERROR`.
- Library behaviour on a torn length, not a harness artifact. A torn length can make the data block of an element run past the end of its sector. `fcb_flash_read` refuses such a read with `-EINVAL` (`third_party/zephyr/subsys/fs/fcb/fcb.c`, the sector-end check). `fcb_getnext_in_sector` returns with the entry moved to that element, and `fcb_getnext_nolock` (`third_party/zephyr/subsys/fs/fcb/fcb_getnext.c`) returns 0 without advancing it. `settings_fcb_load_priv` then calls `fcb_getnext` again on the same entry, so the walk repeats the refusal and does not end. The refusal is the library's own bounds check on its flash, so it does not depend on the simulator: a power cut is not needed for the walk to see it.
- The stall that the explorer recorded for the erase preload of seed `0x20261018` (a torn erase at flash operation 16695296, with the settle switch, one mixed byte and one erase deviation) refuses the block at device address 4092 with length 32, which crosses the end of sector 0 at 4096. Which bit values of a torn length give that block, and whether a real chip leaves such a length, is not verified: see [Read budget](#read-budget).
- The nested sweep refuses this target (see [Scan target](#scan-target)), so it cuts no read of the walk.

Every store callback returns `INVALID_ARGUMENT` for a NULL adapter.

## Read budget

`settings_flash_run_call` (`src/settings_flash.h`) runs each library call of the adapter (mount, put and remove) with a budget of `SETTINGS_FLASH_READ_BUDGET_PER_CALL` reads, 16000000. The shim counts the reads of the call. The read that would exceed the budget is not performed: the shim stores its address and length and returns to the entry of the call with `longjmp`. A mount then returns `READ_BUDGET_EXCEEDED`, and a put or a remove returns `IO_ERROR`. `zephyr_settings_kv_last_read_stall` reports the budget and the address and length in bytes of that read, for the last call that stopped.

The budget is a bound of the model: a call that needs more reads than the budget has not ended in the model, and the walk over a refused block is such a call. It is set above the largest call of the adapter's own tests, with a wide margin: one put into a full store makes 1181895 reads, so the budget is about thirteen times that. The normal runs of the first erase case of seed `0x20261018` make at most 43722 reads on a mount and 30496 reads on a put, far below both.

The scan target maps a mount that stops to `SCAN_STATUS_READ_BUDGET_EXCEEDED`, which the campaigns record as `recovery_did_not_end` ([scan campaign](scan-campaign.md)). A stop of a put or a remove is not mapped to a rule by the scan target.

Not verified: which bit values of a torn length the flash of a real chip leaves, and whether the block that the stall refuses can appear on such a chip. The fault model has no row for this state yet, so the state is a bound of the simulated walk and no more.

## Compaction

When the active sector cannot take a record, `settings_fcb_save_priv`
(`third_party/zephyr/subsys/settings/src/settings_fcb.c`) calls `settings_fcb_compress`, up to one
time less than the sector count. The compression appends a copy of each live record to the active
sector, then `fcb_rotate` erases the oldest sector. Each erase therefore comes from one
compression, and a compression is what a workload that fills the store triggers.

## Tests

`tests/adapters/zephyr_settings/test_zephyr_settings_kv.c` covers the store: the round trip of a
value, a get that does not fit, the NULL adapter, the four-byte key, the empty and the longest
values, values across `reopen`, a create that is refused for a device that reads words, the refusal
of a second adapter while the first is alive, a format that a power cut refuses with `LIBRARY_ERROR`, a
put that a power cut refuses with `IO_ERROR`, a put into a full store that is refused with `NO_SPACE`,
and three seeded workloads.

The loaded copy has tests of its own in the same file: a get after a mount and a remove followed by lookups each run no flash operation, a put that overwrites a key is read back from the copy, a refused put leaves the copy unchanged, the calls before the first mount are refused with `IO_ERROR`, and a power cut that interrupts a mount's load fails the mount with `LIBRARY_ERROR`.

The seeded workloads use the three seeds `0x7A11CE`, `0x20261018` and `0x20261019`, each of 1000
operations on a store of 8 sectors of 512 bytes. A store of 16 sectors of 4096 bytes is not used for
them, because the oracle's get on every tracked key makes the run quadratic in the store size. Each
step is checked against the reference model, and each workload must meet a get and a delete of an
absent key. The measured counts are:

| Seed | Absent gets | Absent deletes | Erases in 1000 operations, format excluded |
|---|---|---|---|
| `0x7A11CE` | 188 | 191 | 18 |
| `0x20261018` | 154 | 166 | 19 |
| `0x20261019` | 143 | 151 | 19 |

The test asserts each count.

`tests/adapters/zephyr_settings/test_zephyr_settings_scan.c` covers the scan target's name, its layout,
a round trip through it, and the one-key update of seed `0x20261018` after 2039 filler puts. That update
erases one sector holding programmed bytes, and the update after 2038 filler puts erases none. The count
is the one the flash trace of the update shows. The library's plan search, `scan_plan_preload`, measures
every count from 0 up to the plan, so the test pins the literal count, and the trace test above checks both
sides of it.

## Scan target

`zephyr_settings_scan_target` (name `zephyr_settings`, module in `src/scan_target.c`) runs this adapter
for the scan tools on the layout `16x4096-prog1`, the only layout it accepts. It sets `static_binding`,
and it sets neither `suspend` nor `resume`, because the subsystem's globals cannot be released while
another instance runs. The nested sweep therefore refuses this target, as its rule for a static
binding without `suspend` requires.
