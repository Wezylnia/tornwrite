# Library footprint

`scripts/library-footprint.sh` measures the static footprint of the seven libraries of the comparison: littlefs,
FlashDB, SPIFFS, flashkv, Zephyr NVS, ZMS and ESP-IDF NVS. It uses the cross compiler and code generation flags of
[`scripts/engine-footprint.sh`](../scripts/engine-footprint.sh) (Cortex-M3, Thumb, `-Os`), so the sizes read beside the
engine's. It prints one record per library in the format of [record-schema.md](record-schema.md#footprint-result-record).
The heap is not measured by this script; see [Heap](#heap).

## Quantities

| Field | Definition |
|---|---|
| `rom_text_bytes` | `.text` of the library's objects and of its port's objects |
| `rom_rodata_bytes` | `.rodata`, `.init_array`, `.fini_array` and `.preinit_array` of the same objects |
| `rom_data_bytes` | `.data` of the same objects: the initial values, which the flash image stores |
| `rom_bytes` | the sum of the three fields above |
| `ram_data_bytes` | `.data` of the same objects: the RAM copy of the initial values |
| `ram_bss_bytes` | `.bss` of the same objects |
| `caller_buffer_bytes` | `WL_KEY_BYTES + 2 * WL_VALUE_BYTES`, from `harness/workload/include/workload/workload.h`: the key, the value of a put and the value of a get |
| `stack_bytes` | the deepest stack of the library's operations, plus the deepest stack of its port callbacks |
| `heap_peak_bytes`, `heap_peak_allocations` | null in the static record |
| `ram_bytes` | `ram_data_bytes + ram_bss_bytes + caller_buffer_bytes + heap_peak_bytes + stack_bytes`, null until the heap peak is known |

The library's objects are its vendor sources, the port and key-value files of its adapter, and for flashkv the engine's
sources. The sizes come from the compiled objects before the link, so a function that the link would drop is still
counted: the ROM fields bound the linked image from above.

## Stack

`scripts/stack-depth.py` follows direct calls only. The workload calls a library through its `kv_store` table, so each
key-value operation (`put`, `get`, `remove`, `sync` and `reopen`) is an entry. The functions that build the table and
create, format and mount the adapter are linked as roots, which keeps their static functions in the link.

A library that calls its port through a function pointer has its port callbacks as entries of their own: littlefs's
block functions, FlashDB's FAL functions, SPIFFS's HAL functions and flashkv's port functions. Their deepest stack is
added to the deepest operation. The sum is an upper bound, because a callback can run from any operation. Zephyr NVS,
ZMS and ESP-IDF NVS call their flash functions directly, so those calls are part of their operation graphs.

The call graph keeps only the functions that the library's objects define, the functions with a line in a `.su` file of
the build. The C library's function bodies are left out, so a call into the C library adds zero stack bytes and a cycle
inside the C library is not reported. A cycle among the library's own functions makes the script exit 1.

## Not counted

- The C library: newlib from the toolchain, linked with `-specs=nosys.specs`. Its code, data and stack frames are not
  counted, for every library. The printf family is part of it; see [The printf family](#the-printf-family).
- The C++ runtime (libstdc++ and libsupc++), which the ESP-IDF NVS link needs. Its code and data are not counted, for
  every library.
- The device interface. `scripts/footprint/flashsim_shim.c` defines the flashsim calls that the ports make: every
  request succeeds and nothing is stored.
- The lock interface. `scripts/footprint/sys/lock.h` extends the newlib header with the `_lock_t` type and the lock
  calls of the ESP-IDF NVS platform layer, and `scripts/footprint/lock_shim.c` defines them as no-ops, because the
  footprint build has no threads.
- The shims are linked into every library's build and appear in no size field.
- The allocator's own overhead. The heap counts are requested bytes of live blocks; see [Heap](#heap).

## The printf family

The C library's printf code is linked, and not counted, into the libraries that reach it:

- littlefs calls `printf` from its error log: `LFS_ERROR` in `third_party/littlefs/lfs_util.h`, which `lfs_alloc` calls on
  an allocation failure. Its `LFS_ASSERT` calls `__assert_func`.
- Zephyr NVS and ZMS call `__assert_func` from their assertion macros. Newlib's `__assert_func` prints the message with
  the printf family. Neither object contains a logging call.
- FlashDB, SPIFFS and flashkv reference neither `printf` nor `__assert_func`.

So the record of littlefs, Zephyr NVS and ZMS understates the image that the library links with its logging and assertion
paths. The printf code is outside the measured sizes.

## Configuration

Each library is built with the compile-time configuration of its adapter: FlashDB's `adapters/flashdb/config/fdb_cfg.h`
and `fal_cfg.h`, SPIFFS's `adapters/spiffs/config/spiffs_config.h`, and the headers of the other adapters. littlefs,
Zephyr NVS and ZMS take their geometry at run time, so the workload's geometry (16 sectors of 4096 bytes, program unit of
one byte) is not part of the compiled code.

Vendor C sources are compiled with `-std=gnu11` and no project warnings, and the ESP-IDF C source with `-std=gnu17`. The
ESP-IDF C++ sources are compiled with `-std=gnu++2b -fno-exceptions -fno-rtti` and `ESP_PLATFORM`, the standard and flags
of the ESP-IDF host build in [`adapters/esp_idf_nvs/CMakeLists.txt`](../adapters/esp_idf_nvs/CMakeLists.txt). Project
sources (the engine, the ports and the key-value files) are compiled as C11 with the project warnings. The warnings are
printed to the build log and do not stop the measurement, because the sizes do not depend on them. The engine's footprint
in `scripts/engine-footprint.sh` keeps `-Werror`.

## ESP-IDF NVS

The NVS sources are compiled with `ESP_PLATFORM` and without `LINUX_TARGET`. The host build defines both. Without
`LINUX_TARGET`, `nvs_partition_lookup.cpp` and `nvs_partition_manager.cpp` include the encrypted partition header, which
includes `mbedtls/aes.h`. The sparse ESP-IDF checkout has no mbedtls, so the record of this library is `not_measured`, with
the first compiler error as its reason. With `LINUX_TARGET`, the encrypted partition code is left out, as in the host build.

## Heap

The heap peak and the allocation peak come from a host build of the comparison workload that links the allocation wrappers
of `scripts/footprint/heap_wrap.c` with `--wrap` for `malloc`, `calloc`, `realloc`, `free` and the C++ `operator new` and
`operator delete`. The wrappers count requested bytes and live blocks, without the allocator's own overhead. Their counters
are file-scope state; see [architecture.md](architecture.md). The heap run needs the comparison workload and is a separate
step from the static step.

## Checks

- CTest: `footprint.heap_wrap` (the wrappers), `footprint.record` (the record builder) and `footprint.stack_depth` (the
  stack-depth script).
- `scripts/check.sh library_footprint` runs the script. It exits 0 when no library recurses, 1 when a library recurses or a
  measurement step fails, and 2 when a tool is missing.
