# Zephyr ZMS Adapter

The adapter runs the ZMS key-value store of Zephyr v4.4.2 (`subsys/kvss/zms/zms.c`) on a simulated
NOR flash (`flashsim`) and exposes it through the common `kvapi` interface. The library sources are
the pinned submodule in `third_party/zephyr` and are compiled unmodified; the release and license
are recorded in [`third-party.md`](third-party.md).

## Build on the host

ZMS is compiled outside Zephyr's build system. The Zephyr headers that `zms.c` and its CRC8 source
include, other than `zephyr/kvss/zms.h` and `zephyr/sys/crc.h`, come from `adapters/zms/compat`,
which is searched before Zephyr's own include directory:

| Header | What it provides |
|---|---|
| `zephyr/kernel.h` | `struct k_mutex` and its calls. The host runs ZMS from one thread; the mutex counts how often it is held and asserts that every unlock matches a lock. |
| `zephyr/device.h` | The `struct device` declaration. Its definition is the adapter's flash device. |
| `zephyr/drivers/flash.h` | The flash driver calls that ZMS makes, `struct flash_parameters` and `FLASH_ERASE_C_EXPLICIT`, with Zephyr's signatures; macros map Zephyr's names of the calls to the driver's. |
| `zephyr/logging/log.h` | The logging macros; the messages are discarded. |
| `zephyr/sys/util.h` | The utility macros that ZMS uses: `MIN`, `ARRAY_SIZE`, `BIT`, `GENMASK`, `GENMASK64`, `FIELD_GET`, `FIELD_PREP`, `DIV_ROUND_UP`, `SIZEOF_FIELD` and `IS_ENABLED`. |
| `zephyr/sys/__assert.h` | The assertion macros, mapped to `assert`. |
| `zephyr/toolchain.h` | `__packed`, `__weak`, `BUILD_ASSERT` and `ZTESTABLE_STATIC`. |
| `zephyr/types.h` | The fixed-width integer types. |

No Kconfig option is defined, so ZMS builds with its defaults: 32-bit ids (`CONFIG_ZMS_ID_64BIT` is
not defined), no lookup cache (`CONFIG_ZMS_LOOKUP_CACHE`) and no data CRC (`CONFIG_ZMS_DATA_CRC`).

## Flash driver

`zms_flash_device_init` binds a `struct device` to a `flashsim` device
(`adapters/zms/src/flash_device.c`). A sector is one ZMS sector, the write block is the program
unit, the erased value is `0xFF`, and the device has the explicit erase capability.
`flash_read` and `flash_write` map to `fsim_read` and `fsim_program`; `flash_erase` erases whole
sectors and refuses a range that does not start and end on a sector boundary. Every call returns
`-EINVAL` for a range off the device and `-EIO` when the simulator refuses an operation, a power cut
included. The device must read single bytes, because ZMS reads byte ranges at any offset.

The driver defines its calls under the prefix `zms_flash_device_`, and the compatibility header
`zephyr/drivers/flash.h` maps Zephyr's names (`flash_read`, `flash_write`, `flash_erase`,
`flash_get_parameters` and `flash_get_page_info_by_offs`) to them. ZMS compiles unchanged, and a
program can link ZMS beside the Zephyr NVS adapter, whose driver defines Zephyr's names itself.

## Keys and values

ZMS addresses each entry by a 32-bit id. A key is four bytes, read as a little-endian number; a key
of another length, and the id `0xFFFFFFFF` that ZMS reserves for its own header entries, are
`INVALID_ARGUMENT`. A value holds 1 to 256 bytes (`ZMS_KV_MAX_VALUE_BYTES`).

| Operation | Behaviour |
|---|---|
| `zms_kv_format` | Erases every sector, then mounts ZMS on the erased flash. |
| `zms_kv_mount` | `zms_mount` with one ZMS sector per flash sector. |
| `zms_kv_destroy` | Frees the adapter; ZMS keeps no state that needs closing, so the flash is not touched. |
| `put` | `zms_write`. A full flash is `NO_SPACE`. |
| `get` | One `zms_read` into the adapter's 256-byte buffer, then a copy; a value that does not fit is `BUFFER_TOO_SMALL` and leaves the outputs unchanged. |
| `remove` | `zms_get_data_length`, then `zms_delete`. ZMS deletes an absent id without an error, so the length check gives `NOT_FOUND` first. |
| `sync` | Returns OK: ZMS writes each entry before its call returns. |
| `reopen` | Clears a power cut on the device and mounts ZMS again. |
| `maintenance.collect` | `zms_sector_use_next`: a sector switch that collects. It closes the active sector (a junk entry in every unused entry slot, then the close entry), activates the next sector, and collects the sector after that: a closed sector has its live entries copied into the new active sector, and the collected sector is erased with a fresh empty entry. A sector that was never used is erased when it becomes active. The call erases on every call, so it wears the flash; the library's own warning says so. A failure is `IO_ERROR`. The store has no transaction or snapshot members. |

Every store callback returns `INVALID_ARGUMENT` for a NULL adapter. The adapter and its flash driver
keep no global state.

## Tests

`tests/adapters/zms/test_zms_collect.c`: the collection: the sectors erased by the first three calls,
the call that copies the live key out of the first sector and the wrap to it, the cut that returns
`IO_ERROR`, the adapter that is not mounted, which returns `IO_ERROR`, and the NULL adapter.

`tests/adapters/zms/test_zms_kv.c`: format, put, get and remove round trips; an overwrite; a get that
does not fit; the NULL adapter; the empty value; the key and value limits, including the reserved id;
values across a new adapter on the same flash and across `reopen`; a refused device; and three seeded
workloads compared with the reference model after every step. The first workload reaches an erase,
which the test asserts.

## Scan target

`zms_scan_target` (name `zms`, module in `src/scan_target.c`) runs this adapter for the scan campaign
on three layouts, `16x4096-prog1`, `4x16384-prog1` and `7x131072-prog1`, and is run with
`build/gcc/tools/run_scan zms <layout> <output.jsonl> <seed>`.

The layouts take the sector count and size from the device at create, with read and program units of
1 byte. The target refuses any other layout (`zms_scan_supports_geometry` in `src/scan_target.c`).
ZMS keeps an entry's offset in 32 bits (`third_party/zephyr/subsys/kvss/zms/zms_priv.h`: `ADDR_OFFS_MASK`
at line 20, and the offset field of `struct zms_ate` at line 77), so 128-Kbyte sectors are within its limits. On
the two STM32F407 layouts the campaign writes the records of the 4096-byte campaign, and each cut index
is the operation index of the update on that layout (`tests/adapters/zms/test_zms_scan.c`).

ZMS ids are 32 bits wide, as the
campaign's keys are, so the target's store is the adapter's store: each four-byte key is passed to
ZMS as its id. The campaign's key id is the two 32-bit halves of the seed combined by exclusive or;
the probe key is that id plus one, and the filler key of a preload that id plus two, modulo 2^32. The
reserved id `0xFFFFFFFF` sets the limits:

- A key id of `0xFFFFFFFF` is refused with `INVALID_ARGUMENT`, so the campaign stops with `IO_ERROR`
  at its first put.
- A key id of `0xFFFFFFFE` has the reserved id as its probe key. The check that the probe key is
  absent is refused with `INVALID_ARGUMENT`, a store error, so the cases that reach the write probe
  report `store_error_during_check`.
- A key id of `0xFFFFFFFD` has the reserved id as its filler key, so the preloaded campaign stops
  with `IO_ERROR` at its first filler put.

### What the campaign finds

For the seed `0x20261018`, `tests/adapters/zms/test_zms_scan.c` pins every record of the plain and
the retry campaigns and every violating record of the two preloaded campaigns, and explains each from
the library sources:

| Campaign | Records | Violations by rule |
|---|---|---|
| plain | 8 | `recovery_not_writable` 4, `confirmed_write_missing` 1 (weak sector) |
| `retry` | 6 | `confirmed_write_missing` 1 |
| `preload` | 559 | `recovery_not_writable` 273, `recovery_mount_failed` 1, `confirmed_write_missing` 1 (weak sector) |
| `retry preload` | 557 | `confirmed_write_missing` 270, `recovery_mount_failed` 1, `mount_divergence` 1 |

Three behaviours of `subsys/kvss/zms/zms.c` give the violations outside the weak-sector case:

- **Data that no ATE names: a library defect.** A put programs its data and then its ATE (`zms_flash_write_entry`).
  The mount sets the data write address from the last valid ATE (`zms_recover_last_ate`) and checks
  that the next ATE slot is erased (`zms_init`), but not the data area. A cut between the two
  programs leaves the update's data at the next data write address. The next put with data outside
  its ATE programs over it and stores the AND of the two values, and ZMS keeps no data CRC by
  default, so the write probe reads back other bytes (`recovery_not_writable`). A retried put of the
  same value programs the same bytes and passes, unless the cut left unstable bits, which a program
  does not settle (`confirmed_write_missing`, or `mount_divergence` between two mounts). The field report
  of this defect is zephyr#121747; the clean cut before the update's entry program is pinned by
  `tests/regressions/zms/test_zms_recorded_cuts.c`, test `test_clean_cut_before_the_update_ate_fails_the_write_probe`.
- **An open sector without an empty ATE: a library defect.** A put that closes a sector writes the close ATE,
  then erases the next sector and writes its empty ATE (`zms_sector_close`, `zms_gc`). A cut between the
  two leaves a closed sector followed by a sector with no valid empty ATE. The mount does not repair this
  window. The mount takes that sector as the open one and its cycle counter from the invalid empty ATE
  (`zms_init`), while a lookup checks each ATE against cycle 0, which `zms_get_sector_cycle` gives a sector
  without an empty ATE. No entry written after the mount is found: the write probe fails, and a retried
  update is lost. The clean cut after the close ATE of sector 0 is pinned by
  `tests/regressions/zms/test_zms_recorded_cuts.c`, test `test_clean_cut_after_the_close_ate_fails_the_write_probe`.
- **A torn erase of the next sector.** When the torn erase leaves unstable bits in every ATE slot of
  that sector, the mount's search for an erased ATE slot reaches the data write address, and
  `zms_init` returns `-ESPIPE`. `zms_mount` does not erase the sector again, so the mount fails
  (`recovery_mount_failed`).

The weak-sector case marks every sector weak at once, a state that one power cut does not produce,
so its outcome is a stress-case outcome: ZMS does not read back what it programs, and the accepted
update holds other bytes (`confirmed_write_missing`).

### What the maintenance workload finds

A maintenance run with no power cut names `confirmed_write_missing` on ZMS after a mount, when the
open sector holds one particular state. `subsys/kvss/zms/zms.c` gives it:

- **A data write address of 0 after a mount.** A sector switch copies the live entries of the
  collected sector into the new active sector, newest first, and the gc-done ATE after them records
  the data write address (`zms_gc`). The mount passes the address of the open sector's close ATE to
  `zms_recover_last_ate`, which steps back two ATEs before it reads (`zms.c:636`). The step is meant
  to skip the empty and close ATEs, so the first entry slot, the third ATE from the sector end, is
  never read. When that slot holds the only ATE with data outside the ATE, the recovered data write
  address is the start of the sector, and the next put with such data programs it over the copied
  record. A NOR program leaves old AND new, and ZMS keeps no data CRC by default, so both keys read
  back the AND of the two values.
- **Two ways reach the state, and no power cut takes part.** The collection (`zms_sector_use_next`)
  copies the one live record of the collected sector. A put that closes a sector does the same when
  it holds its data inside its ATE, or is a delete, and so adds no ATE with data outside the ATE. A
  switch that copies a second record leaves the address right, since the mount reads the second
  slot, and a put that follows the switch without a restart is stored after the copy, since the
  library keeps the address in RAM.

`tests/regressions/zms/test_zms_remount_data_address.c` pins the flash state of both ways byte by
byte, and the two cases that stay right.

### A torn put entry that passes the CRC

A maintenance run reports `store_error_during_check` (a get of the store failed while the oracle
copied the value of the first mount) on ZMS after a power cut that tears the program of a put's ATE. `subsys/kvss/zms/zms.c`
gives it:

- **The CRC is checked, the offset is not.** The CRC byte is the first byte of the 16-byte ATE, so
  a torn program leaves it holding the CRC of the complete ATE, with the bytes after the interrupted
  byte erased. `zms_ate_valid` accepts the entry when the 8-bit CRC of the bytes that are read
  equals that byte and the cycle byte is the sector's. The interrupted byte reads as one of several
  values, and for one of them the CRC matches. `zms_read_hist` then reads the value at the sector
  start plus the offset of the entry (`zms.c:1792-1796`), and `zms_recover_last_ate` adds the offset
  to the sector start for the data write address of the mount (`zms.c:643-658`). Neither compares
  the offset with the sector size.
- **The cut.** Operation 174 of the maintenance workload of seed `0xB71D3E66` (48 keys, 300
  operations, `16x4096-prog1`) puts key 36, and the cut tears its ATE after 10 bytes, with bits 0, 1
  and 3 of byte 10 unstable. Read as `0x7B`, byte 10 gives the entry the CRC byte it holds, and the
  ATE is `D3 01 10 00 24 00 00 00 20 00 7B FF FF FF FF FF`, whose offset is `0xFF7B0020`. The flash
  driver refuses that read off the device with `-EINVAL`, and the get returns `IO_ERROR`. Read as
  `0x70` or any of the six other values, the entry is skipped, and the replay ends in the write
  probe (`recovery_not_writable`), as it does for the torn puts of the scan.
- **A programmed prefix with an erased tail is what a torn program leaves** (`docs/fault-model.md`,
  "Torn program"), and the unstable bits of the interrupted byte read as either value, so every
  byte of the ATE has a value that a real chip can read.

`tests/regressions/zms/test_zms_torn_entry_offset.c` pins the ATE bytes and the failing get on a
formatted store, the get of each of the eight values of byte 10, and the replay of the cut with the
mount that accepts the entry and with the mount that skips it.

### A torn close entry that passes the CRC

The close ATE of a sector has the same gap (`zms_close_ate_valid`, `zms.c:493`). The 127th put of a
16-byte value on sector 0 of a formatted `16x4096-prog1` store does not fit the sector and closes it
with the close ATE `74 01 00 00 FF FF FF FF F0 07 00 00 FF FF FF FF` at offset 4064. When the
program of that ATE is torn after 9 bytes, byte 9, which is meant to hold `0x07`, reads as one of 32
values. For `0x57` the CRC-8 of the bytes that are read is `0x74` again, so the entry reads
`74 01 00 00 FF FF FF FF F0 57 FF FF FF FF FF FF` and its offset is `0xFFFF57F0`. The mount accepts
it, because the low byte of the offset keeps the distance from the sector end a multiple of 16.

A walk over the entries that leaves the sector adds that offset to the sector start
(`zms_compute_prev_addr`, `zms.c:664-699`). The flash driver refuses the read off the device with
`-EINVAL`, and the get returns `IO_ERROR`, for each stored key and for a key that the store does not
hold. Each of the other 31 values of byte 9 leaves the gets working.

`tests/regressions/zms/test_zms_torn_close_entry_offset.c` pins the bytes of the close entry after
the 126th and the 127th put, the `IO_ERROR` of the gets on the store with the torn entry, and the
outcome of the get for each of the 32 values of byte 9.
