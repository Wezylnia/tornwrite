# ESP-IDF NVS Adapter

The adapter runs the NVS key-value store of ESP-IDF v5.5.6 (the `nvs_flash` component) on a
simulated NOR flash (`flashsim`) and exposes it through the common `kvapi` interface. The library sources are the pinned submodule in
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

## Keys and values

`esp_idf_nvs_kv` (`adapters/esp_idf_nvs/src/esp_idf_nvs_kv.c`) exposes NVS through `kvapi`, and calls
only the C interface of `nvs.h` and `nvs_flash.h`. NVS names an entry by a string of at most 15
characters within a namespace. A key holds 1 to 7 bytes (`ESP_IDF_NVS_KV_MAX_KEY_BYTES`) and is stored
under its lowercase hexadecimal name, two characters per byte, so the four-byte key `6b 00 00 00`
is the entry `6b000000`. Every entry is in the namespace `kv` of the partition `nvs`. A value holds 1
to 256 bytes (`ESP_IDF_NVS_KV_MAX_VALUE_BYTES`) and is stored as a blob. Other lengths are
`INVALID_ARGUMENT`.

| Operation | Behaviour |
|---|---|
| `esp_idf_nvs_kv_create` | Binds the device to the partition shim; a second adapter while one is alive is `BUSY`. |
| `esp_idf_nvs_kv_format` | `nvs_flash_erase_partition_ptr`, which erases every sector, then a mount. |
| `esp_idf_nvs_kv_mount` | `nvs_flash_init_partition`, then `nvs_open_from_partition` of the namespace for reading and writing, which writes the namespace entry when the flash has none. A mounted adapter is unmounted first. |
| `esp_idf_nvs_kv_destroy` | `nvs_close` and `nvs_flash_deinit_partition`, which write nothing to the flash, then the partition is unbound. |
| `put` | `nvs_set_blob`, then `nvs_commit`. NVS writes nothing when the value is unchanged. A full store (`ESP_ERR_NVS_NOT_ENOUGH_SPACE`) is `NO_SPACE`, and an allocation that fails in NVS is `NO_MEMORY`. |
| `get` | One `nvs_get_blob` into the adapter's 256-byte buffer, then a copy; a value that does not fit is `BUFFER_TOO_SMALL` and leaves the outputs unchanged. |
| `remove` | `nvs_erase_key`, then `nvs_commit`; an absent key (`ESP_ERR_NVS_NOT_FOUND`) is `NOT_FOUND`. |
| `sync` | `nvs_commit`, which writes nothing: NVS writes each entry before its call returns. |
| `reopen` | Clears a power cut on the device and mounts NVS again. |

Any other failure of NVS is `IO_ERROR`, and so is a store call on an adapter that is not mounted,
whose namespace handle NVS does not know. Every store callback returns `INVALID_ARGUMENT` for a NULL
adapter.

NVS reads a value twice in every get: `nvs_get_blob` first reads the blob index to learn the size
(`Storage::getItemDataSize` in `nvs_storage.cpp`), then reads the index again and the data
(`Storage::readMultiPageBlob`). No call of the C interface returns a value in one read.

A flash read that fails while NVS looks a key up makes NVS report the key absent: `Page::findItem`
marks the page invalid when a read fails (`nvs_page.cpp`), and `Storage::findItem` returns
`ESP_ERR_NVS_NOT_FOUND` once the lookup of every page has failed or missed (`nvs_storage.cpp`). A get
or a remove whose lookup read fails therefore returns `NOT_FOUND`, and the keys of that page stay
invisible until the next mount. A read that fails after the lookup, of the value itself, is
`IO_ERROR`.

A call that returns `ESP_ERR_NVS_INVALID_STATE` makes the adapter initialise NVS and open the
namespace again (`nvs_flash_init_partition`, then `nvs_open_from_partition`) before its next store
call, because `nvs.h` line 40 says that NVS "is in an inconsistent state due to a previous error. Call
nvs_flash_init and nvs_open again, then retry." The call that reported the status still returns
`IO_ERROR`, and the adapter does not retry it: the retry that the header describes is the caller's
choice. A write after a failed program reports this status, because the page refuses its writes
once the failed program has marked it invalid (`nvs_page.cpp`, lines 141 and 158). The reopened
store reads a page as its flash holds it, so the keys committed earlier in that page are found.

## Scan target

`esp_idf_nvs_scan_target` (`src/scan_target.c`) runs the adapter under `scan` as the target
`esp_idf_nvs`. It supports one flash layout: 16 sectors of 4096 bytes, read and programmed one byte at
a time. It refuses the layouts of the STM32F407 boards, `4x16384-prog1` and `7x131072-prog1`: NVS
erases one 4096-byte page at a time (`nvs_page.cpp`, `Page::SEC_SIZE` and the `erase_range` of a
page), which a sector of 16 or 128 Kbytes cannot do. Its store is the adapter's store, so each four-byte campaign key is stored under its
hexadecimal name.

The campaign of seed `0x20261018` finds a key that NVS loses in an overwrite. The overwrite writes the
new value's chunk at offset 128 and then the index that names it, and it erases the old value's chunk
and index last. A power cut after the new chunk's last entry is written, and before the index,
leaves the old value readable in flash. At the next mount, the check that the last item of a page is
not a duplicate (`Page::mLoadEntryTable`, `nvs_page.cpp`, lines 734 to 741) searches the key's chunks
of any version and erases the first one. It belongs to the old value and lies below the new chunk.
The old index then names no data, and `Storage::eraseMismatchedBlobIndexes` (`nvs_storage.cpp`)
erases it, so the key reads as absent. The campaign records this as `cut_partial_value` at operations
176 and 177 of the update, in the plain and the retry campaign. The other workload seeds of
`scripts/soak.sh` show the same rule at the same operations.

Not covered by this document: a torn program at operation 176 gives the same rule under some workload
seeds, and under one seed the second mount reads a different value than the first after a torn
program at operation 178. Neither is classified here.

## Explored cuts

The lazy exploration of seed `0x20261018` with the preload (16x4096-prog1, with the completed units
chosen) reports two cases that `tests/regressions/esp_idf_nvs/test_esp_idf_nvs_explored_cuts.c`
replays. In both, the cut leaves bits of one byte unstable, and the first instance and the second
mount read the byte differently. Line numbers are those of
`third_party/esp-idf/components/nvs_flash/src/nvs_page.cpp`.

- **Entry state.** Operation 9651 programs the entry state word of page 15 at `0x0f020`, which moves
  entry 0 from EMPTY to WRITTEN, and the cut leaves bit 0 unstable. A mount that reads the entry as
  WRITTEN returns the new value. A mount that reads it as EMPTY finds an entry header that is not
  erased and marks the entry ERASED (lines 607 to 635), and the key reads as absent.
- **Page header CRC.** With the retry, operation 9649 programs the 32-byte header of page 15, and the
  cut leaves four bits of the last byte, the high byte of the header CRC, unstable. A mount that
  reads the CRC as written uses the page, and the retried put writes into it. A mount that reads the
  byte as `0xff` finds the CRC wrong and takes the page as corrupt (lines 69 and 70), and the key
  reads as absent.

## Tests

`tests/adapters/esp_idf_nvs/test_esp_partition.c`: the partition that the bind describes; the refusal
of a second device, of a NULL argument and of a device that NVS cannot use; the lookup by type,
subtype and label; writes and reads, the NOR bit rule of a raw write and the erase of whole sectors;
the bounds of each call at the end of the partition and one byte past it; a foreign, NULL or unbound
partition; and a power cut in each call.

`tests/adapters/esp_idf_nvs/test_esp_idf_nvs_scan.c`: the scan target's name and flash layout; the
campaign of seed `0x20261018` in four modes (plain, retry, preload, and retry with preload), each record
compared whole; and the preload plan, which erases a sector after 628 filler puts and not after 627.

`tests/adapters/esp_idf_nvs/test_esp_idf_nvs_kv.c`: format, put, get and remove round trips; an
overwrite; the hexadecimal name of a key, read back through the C interface of NVS; keys of every
length from three seeds, compared with a model of the test; a get that does not fit; the NULL
adapter, an unmounted adapter, the empty and NULL value, and the key and value limits; values across
a new adapter on the same flash and across `reopen`; a second adapter while one is alive and a
refused device; a full store; power cuts in a put, a get, a remove, a format and a mount; and three
seeded workloads compared with the reference model after every step. The first workload, 10,000
operations, makes NVS erase a sector, which the test asserts.

`tests/regressions/esp_idf_nvs/test_esp_idf_nvs_explored_cuts.c`: the two explored cases above,
replayed with `scan_run_deferred_case`, each with every field of its outcome, beside the sequence
that differs from it in its last choice and reports no violation.
