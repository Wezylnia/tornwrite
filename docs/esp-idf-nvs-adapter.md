# ESP-IDF NVS Adapter

The adapter runs the NVS key-value store of ESP-IDF v5.5.6 (the `nvs_flash` component) on a
simulated NOR flash (`flashsim`). The library sources are the pinned submodule in
`third_party/esp-idf` and are compiled unmodified; the release, the license and the checked-out paths
are recorded in [`third-party.md`](third-party.md).

## Build on the host

NVS is written in C++. It is compiled outside the ESP-IDF build system, by the `esp_idf_nvs_vendor`
target of `adapters/esp_idf_nvs/CMakeLists.txt`, the only CMake file that enables the C++ compiler
([architecture](architecture.md#rules)):

- **Sources.** The C++ sources that the component's host build compiles (target `linux` in
  `components/nvs_flash/CMakeLists.txt`), without the bootloader reader `nvs_bootloader.c`, and the
  host CRC32 routine of `esp_rom` (`components/esp_rom/linux/esp_rom_crc.c`) that checks the entries.
- **Flags.** The C++ standard of the ESP-IDF host build, the first of `gnu++2b`, `gnu++20`,
  `gnu++2a`, `gnu++17` and `gnu++14` that the compiler accepts; no exceptions and no RTTI;
  `ESP_PLATFORM` and `LINUX_TARGET` defined; each function and object in a section of its own. The CRC
  routine is C, compiled as `gnu17`.
- **Link.** The executables that link NVS are C programs. They take the runtime libraries of the C++
  compiler from the library's interface, and link with `--gc-sections`, as every ESP-IDF build does.
  The host build needs the section collection: the secure init path of `nvs_partition_manager.cpp`,
  which nothing here calls, names the encrypted partition lookup that `nvs_partition_lookup.cpp`
  leaves out for `LINUX_TARGET`.

The ESP-IDF headers that the sources include and the sparse checkout leaves out come from
`adapters/esp_idf_nvs/compat`:

| Header | What it provides |
|---|---|
| `sdkconfig.h` | `CONFIG_IDF_TARGET_LINUX`. No NVS option is defined, so each keeps its Kconfig default: no encryption, return codes for internal errors, no legacy handling of a key reused with another type, and no cache in external RAM. |
| `esp_log.h` | The logging macros `ESP_LOGE`, `ESP_LOGW`, `ESP_LOGI` and `ESP_LOGD`; the messages are discarded. |
| `esp_heap_caps.h` | Nothing: NVS includes it for the allocation calls of its cache in external RAM, which is off. |
| `spi_flash_mmap.h` | `SPI_FLASH_SEC_SIZE` (4096) and `ESP_ERR_FLASH_OP_FAIL`, with the values of ESP-IDF v5.5.6. |

The headers `esp_err.h`, `esp_attr.h`, `esp_bit_defs.h`, `esp_compiler.h`, `esp_partition.h` and
`esp_rom_crc.h` are the ESP-IDF ones.

## Partition shim

NVS reaches the flash through the partition calls of `esp_partition.h`. The shim
(`adapters/esp_idf_nvs/src/partition.c`, module `esp_idf_nvs_partition`) implements the calls that NVS
makes on a `flashsim` device, after the host implementation of ESP-IDF
(`components/esp_partition/partition_linux.c`).

- **The partition.** `esp_idf_nvs_partition_bind` binds a device as the one partition of the shim: a
  data partition of subtype NVS, labelled `nvs`, at address 0, covering the whole device, with one
  sector as its erase size. The device must have sectors of 4096 bytes, the NVS page size, read and
  program single bytes, as the SPI flash of an ESP32 does, and hold at most `UINT32_MAX` bytes.
- **The binding.** NVS finds its partition with `esp_partition_find_first`, which takes no context,
  so the shim keeps a single static binding to the bound device. A second bind while a device is
  bound returns `BUSY`; `esp_idf_nvs_partition_unbind` releases it.
- **The calls.** `esp_partition_find_first` returns the bound partition for its type, subtype and
  label, or for no label. `esp_partition_read` and `esp_partition_write` map to `fsim_read` and
  `fsim_program`, one device call each; the raw variants act the same, because the partition is not
  encrypted. `esp_partition_erase_range` erases each sector of its range in order.
  `esp_partition_get_main_flash_sector_size` returns 4096.
- **The statuses.** A range that starts past the partition is `ESP_ERR_INVALID_ARG`, and one that
  ends past it `ESP_ERR_INVALID_SIZE`. An erase whose start or length is not a whole number of
  sectors is `ESP_ERR_INVALID_ARG` or `ESP_ERR_INVALID_SIZE`. A NULL partition, a partition other
  than the bound one, and a NULL buffer with a nonzero length are `ESP_ERR_INVALID_ARG`. A device call
  that fails, a power cut included, is `ESP_ERR_FLASH_OP_FAIL`, the status of a failed flash
  operation in ESP-IDF.

A write is passed to the device as one program. The SPI flash driver of ESP-IDF splits a write at
the program pages of the chip; the shim does not, so a device whose profile has program pages
refuses a write that crosses one.

## Tests

`tests/adapters/esp_idf_nvs/test_esp_partition.c`: the partition that the bind describes; the refusal
of a second device, of a NULL argument and of a device that NVS cannot use; the lookup by type,
subtype and label; writes and reads, the NOR bit rule of a raw write and the erase of whole sectors;
the bounds of each call at the end of the partition and one byte past it; a foreign, NULL or unbound
partition; and a power cut in each call.
