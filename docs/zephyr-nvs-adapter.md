# Zephyr NVS Adapter

The adapter runs the NVS key-value store of Zephyr v4.4.2 (`subsys/kvss/nvs/nvs.c`) on a simulated
NOR flash (`flashsim`) and exposes it through the common `kvapi` interface. The library sources are
the pinned submodule in `third_party/zephyr` and are compiled unmodified; the release and license
are recorded in [`third-party.md`](third-party.md).

## Build on the host

NVS is compiled outside Zephyr's build system. The Zephyr headers that `nvs.c` and its CRC8 source
include, other than `zephyr/kvss/nvs.h` and `zephyr/sys/crc.h`, come from
`adapters/zephyr_nvs/compat`, which is searched before Zephyr's own include directory:

| Header | What it provides |
|---|---|
| `zephyr/kernel.h` | `struct k_mutex` and its calls. The host runs NVS from one thread; the mutex counts how often it is held and asserts that every unlock matches a lock. |
| `zephyr/device.h` | The `struct device` declaration. |
| `zephyr/drivers/flash.h` | The flash driver calls NVS makes, with Zephyr's signatures. |
| `zephyr/logging/log.h` | The logging macros; the messages are discarded. |
| `zephyr/sys/util.h` | `MIN`, `ARRAY_SIZE`, `KB` and `IS_ENABLED`. |
| `zephyr/sys/__assert.h` | The assertion macros, mapped to `assert`. |
| `zephyr/toolchain.h` | `__packed`, `__weak`, `BUILD_ASSERT` and `ZTESTABLE_STATIC`. |
| `zephyr/types.h` | The fixed-width integer types. |

No Kconfig option is defined, so NVS builds with its defaults: no lookup cache
(`CONFIG_NVS_LOOKUP_CACHE`), no data CRC (`CONFIG_NVS_DATA_CRC`) and no initialisation of a bad
region (`CONFIG_NVS_INIT_BAD_MEMORY_REGION`). Every lookup therefore walks the allocation table
entries, and only the entries carry a checksum.

## Flash driver

`zephyr_nvs_flash_device_init` binds a `struct device` to a `flashsim` device
(`adapters/zephyr_nvs/src/flash_device.c`). A page is one sector, the write block is the program
unit, and the erased value is `0xFF`. `flash_read` and `flash_write` map to `fsim_read` and
`fsim_program`; `flash_flatten` erases every sector of its range and refuses a range that does not
start and end on a sector boundary. Every call returns `-EINVAL` for a range off the device and
`-EIO` when the simulator refuses an operation, a power cut included. The device must read single
bytes, because NVS reads byte ranges at any offset.

## Keys and values

NVS addresses each entry by a 16-bit id. A key is four bytes, read as a little-endian number; a key
of another length, the id `0xFFFF` that NVS reserves for its own entries, and larger numbers are
`INVALID_ARGUMENT`. A value holds 1 to 256 bytes (`ZEPHYR_NVS_KV_MAX_VALUE_BYTES`). NVS takes a
data write only up to the sector size less four entries, and reads back at most the sector size less
two entries, where an entry is 8 bytes rounded up to the write block. On the 256-byte sectors of
`8x256-prog16` that is 192 bytes for a write and 224 bytes for a read; the larger sectors take the
full 256 bytes.

| Operation | Behaviour |
|---|---|
| `zephyr_nvs_kv_format` | Erases every sector, then mounts NVS on the erased flash. |
| `zephyr_nvs_kv_mount` | `nvs_mount` with one NVS sector per flash sector. |
| `zephyr_nvs_kv_destroy` | Frees the adapter; NVS has nothing to close, so the flash is not touched. |
| `put` | `nvs_write`. NVS writes nothing when the value is unchanged. A full flash is `NO_SPACE`. |
| `get` | One `nvs_read` of at most the read limit of the layout, into the adapter's 256-byte buffer, then a copy; a value that does not fit is `BUFFER_TOO_SMALL` and leaves the outputs unchanged. |
| `remove` | `nvs_read`, then `nvs_delete`; NVS deletes an absent id without an error, so the read gives `NOT_FOUND`. |
| `sync` | Returns OK: NVS writes each entry before its call returns. |
| `reopen` | Clears a power cut on the device and mounts NVS again. |

Every store callback returns `INVALID_ARGUMENT` for a NULL adapter. The adapter and its flash driver
keep no global state.

## Tests

`tests/adapters/zephyr_nvs/test_zephyr_nvs_kv.c`: round trips, a get that does not fit, the NULL
adapter, the empty value, the key and value limits, values across `reopen`, recovery after a power
cut, a mount by a new adapter and a destroy that writes nothing, a refused device, and 10,000 seeded
operations compared with the reference model after every step.

## Scan target

`zephyr_nvs_scan_target` (name `zephyr_nvs`, module in `src/scan_target.c`) runs this adapter for the
scan campaign on the layouts `16x4096-prog1`, `16x4096-prog4`, `8x256-prog16` and `4x16384-prog1`, the
16,384-byte sectors of the STM32F407 board. It does not take `7x131072-prog1`: NVS keeps the offset inside a sector in 16 bits,
and `nvs_mount` refuses a sector above `NVS_MAX_SECTOR_SIZE`, 64 Kbytes (`subsys/kvss/nvs/nvs.c` and
`nvs_priv.h`). The campaign's keys are four bytes derived from the seed,
and NVS addresses an entry by a 16-bit id, so the target's store passes NVS a key whose two low bytes
are those of the campaign key and whose two high bytes are zero. Keys that differ only in their high
bytes therefore name the same entry. The limits follow from this mapping:

- The campaign's update and its write probe differ in their low sixteen bits, so both keys always map
  to different ids.
- A key whose low sixteen bits are `0xFFFF` is refused with `INVALID_ARGUMENT`, because NVS reserves
  that id. The campaign stops with `IO_ERROR` at its first put for such a seed.
- The write probe of a case uses the workload key's id plus one. A key whose low sixteen bits are
  `0xFFFE` therefore has a probe key whose low sixteen bits are `0xFFFF`. NVS refuses that probe key,
  so the probe fails and the case reports `recovery_not_writable`.
- The filler puts of a preloaded campaign use the workload key's id plus two. A key whose low
  sixteen bits are `0xFFFD` therefore has a filler key whose low sixteen bits are `0xFFFF`. NVS
  refuses it, so the preloaded campaign stops with `IO_ERROR` at its first filler put.

The seeds `0x20261018`, `0x20261019` and `0x20261020` give ids `0x1018`, `0x1019` and `0x1020`.
Tests: `tests/adapters/zephyr_nvs/test_zephyr_nvs_scan.c`.
