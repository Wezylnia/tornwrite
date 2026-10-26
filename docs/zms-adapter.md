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

Every store callback returns `INVALID_ARGUMENT` for a NULL adapter. The adapter and its flash driver
keep no global state.

## Tests

`tests/adapters/zms/test_zms_kv.c`: format, put, get and remove round trips; an overwrite; a get that
does not fit; the NULL adapter; the empty value; the key and value limits, including the reserved id;
values across a new adapter on the same flash and across `reopen`; a refused device; and three seeded
workloads compared with the reference model after every step. The first workload reaches an erase,
which the test asserts.
