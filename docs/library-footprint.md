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

The call graph is the whole linked listing, and its functions are the labels of the listing without the suffixes that
the compiler adds to a transformed function, so two C++ functions that share a name stay apart. A function's frame size
is found by its bare name: a C++ name is demangled with `c++filt`, and its return type, its parameter list, its
qualifiers and the compiler's suffixes are removed, on the `.su` lines and on the labels alike. Where several lines
share a bare name the largest counts, so each function of that name is charged the largest frame, an upper bound. The C
library's functions have no frame size, so a call into the C library adds zero stack bytes. A cycle makes the script
exit 1 only when one of its functions has a frame size, so a cycle inside the C library is not reported.

## Not counted

- The C library: newlib from the toolchain, linked with `-specs=nosys.specs`. Its code, data and stack frames are not
  counted, for every library. The printf family is part of it; see [The printf family](#the-printf-family).
- The C++ runtime (libstdc++ and libsupc++), which the ESP-IDF NVS link needs. Its code and data are not counted, for
  every library.
- The device interface. `scripts/footprint/flashsim_shim.c` defines the flashsim calls that the ports make: every
  request succeeds and nothing is stored.
- The device shim is linked into every library's build and appears in no size field.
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

Vendor C sources are compiled with `-std=gnu11` and the ESP-IDF C source with `-std=gnu17`, both without project warnings.
The ESP-IDF C++ sources are compiled with `-std=gnu++2b -fno-exceptions -fno-rtti`, `ESP_PLATFORM` and `LINUX_TARGET`: the
standard and defines of the ESP-IDF host build in [`adapters/esp_idf_nvs/CMakeLists.txt`](../adapters/esp_idf_nvs/CMakeLists.txt).
The vendor include directories are system directories (`-isystem`), so the warnings of the vendor headers do not reach the
build. Project sources (the engine, the ports and the key-value files, and the device shim) are compiled as C11 with the
project warnings, which are errors, as in `scripts/engine-footprint.sh`.

## ESP-IDF NVS

The NVS sources are compiled with `ESP_PLATFORM` and `LINUX_TARGET`, as the ESP-IDF host build compiles them. This row
is the NVS of the host build without encryption support: its platform layer uses a no-op lock, and the encrypted partition
code, which includes `mbedtls/aes.h`, is left out. A target build with encryption support links the encrypted-partition
code and mbedtls on top of this row, so its image is larger than the row.

## Heap

The heap peak and the allocation peak come from `measure_heap`, a host build of the comparison workload that links the
allocation wrappers of `scripts/footprint/heap_wrap.c` with `--wrap` for `malloc`, `calloc`, `realloc`, `free`, the
plain and the nothrow C++ `operator new` and the plain and the sized `operator delete`, of objects and of arrays. The
wrappers count requested bytes and live blocks, without the allocator's own overhead. Their counters are file-scope
state; see [architecture.md](architecture.md).

`measure_heap <library> <seed-hex>` runs the standard workload of [comparison.md](comparison.md) with one seed and
prints one line with the library, the seed, the steps, `heap_peak_bytes` and `heap_peak_allocations`. Each call into the
adapter, through its scan target (create, destroy, format and mount, mount, and the store it returns) and through its
key-value store (put, get, remove, sync and reopen), runs inside a heap scope. A block that the allocator serves inside
a scope is the adapter's or the library's, and the peaks count only those blocks; the blocks of the flash simulator, the
reference model and the workload are allocated outside every scope. The tool exits 0 after a measured run, 1 when the
run fails, and 2 for an unknown library or a seed that is not a hexadecimal number of 64 bits.

The heap fields of a library are the largest peaks over the sixteen seeds of [comparison.md](comparison.md#seeds). The
heap run is a separate step from the static step: its peaks enter the record through the `heap_peak_bytes` and
`heap_peak_allocations` fields of the input of `scripts/footprint/footprint_record.py`, which then also gives
`ram_bytes`.

## Checks

- CTest: `footprint.heap_wrap` (the wrappers), `footprint.record` (the record builder) and `footprint.stack_depth` (the
  stack-depth script).
- `scripts/check.sh library_footprint` runs the script. It exits 0 when no library recurses, 1 when a library recurses or a
  measurement step fails, and 2 when a tool is missing.
