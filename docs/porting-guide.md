# Porting Guide

This guide shows how to run the `flashkv` engine on a board that the repository does not support yet. It
states what the engine needs from the board's flash, the geometry rules that `fkv_format` checks, and the
parts of the FreeRTOS platform that a board supplies. The two boards of the repository serve as worked
examples. The disk format and the recovery protocol are stated in [disk-format.md](disk-format.md) and
[commit-and-recovery-protocol.md](commit-and-recovery-protocol.md); this guide links to them and does not
repeat their rules.

## 1. The flash port

The engine reaches flash only through `struct fkv_flash_port` in
[`engine/include/flashkv/flash_port.h`](../engine/include/flashkv/flash_port.h). The caller fills it and
passes it to `fkv_format`, `fkv_open`, `fkv_open_shared` and `fkv_worst_case_cost`. The store copies it.

| Field | Meaning |
|---|---|
| `context` | Passed unchanged to `read`, `program` and `erase`. |
| `sector_size_bytes` | Size of every sector, in bytes. |
| `sector_count` | Number of sectors, numbered from 0. The engine uses the last two sectors for its anchors. |
| `program_unit_bytes` | Smallest programmable unit: 1, 2, 4, 8, 16 or 32. |
| `read` | Copies `length_bytes` bytes from the byte offset `address_bytes` into `buffer`. |
| `program` | Writes `length_bytes` bytes from `buffer` at the byte offset `address_bytes`. |
| `erase` | Erases the sector `sector_index` in full. |

`read`, `program` and `erase` return `FKV_PORT_OK` (0) or `FKV_PORT_ERROR` (-1). A power cut is not reported
separately: it appears as `FKV_PORT_ERROR` from the operation that it interrupted.

### What the engine assumes of the port

A port that breaks one of these rules corrupts the store without reporting an error. Each rule is checked
on the board.

1. **Erase.** `erase` sets every byte of the sector to `0xFF`. The engine recognises an erased header and
   an erased slot by their `0xFF` bytes.
2. **Program.** The engine programs a slot only after its sector is erased, and it programs each slot once.
   A program call stores the bytes that it is given, so a read after the call returns them. The engine does
   not depend on how the bits of a program combine: the NOR ports of this repository store the AND of the
   old byte and the data, which is the data on an erased byte.
3. **Units.** Every program call starts at a multiple of `program_unit_bytes`, and its length is a multiple
   of it. A record or an anchor is written with one program call. Its padding is passed as `0xFF`.
4. **Reads.** `read` accepts any offset and any length. The engine reads a record header and then the rest
   of the record, so its reads are not aligned to the program unit.
5. **Failures.** A failing `erase` or `program` returns `FKV_PORT_ERROR`. The engine then marks that sector
   failed for the rest of the session and writes the record in another sector. A port that reports success
   for a failed operation is not supported.

### Readers in other tasks

One task, the writer, calls every function that changes the store. Other tasks may call `fkv_get`,
`fkv_snapshot_take` and the iterator functions when the store is opened with `fkv_open_shared`, which takes a
`struct fkv_lock_port` ([`engine/include/flashkv/lock_port.h`](../engine/include/flashkv/lock_port.h)):
a context and the `acquire` and `release` functions of one mutual-exclusion lock of the RTOS. The engine
holds the lock only while it changes the entries in RAM or its open flag, and never during a flash call, so
a reader waits at most for the entry changes of one write. A reader holds it while it copies one value,
takes one iterator step or copies the entries into a snapshot. A snapshot (`struct fkv_snapshot`, the size
of `FKV_MAX_KEYS` entries) belongs to the task that took it: `fkv_snapshot_get` and the iterator that
`fkv_snapshot_iterator_begin_prefix` or `fkv_snapshot_iterator_begin_range` starts read it without the
lock, and later writes leave it unchanged. The lock need not be recursive, and it must outlive the session.

## 2. Geometry

`fkv_format` and `fkv_open` refuse a port with `FKV_INVALID_ARGUMENT` unless all of these hold (the checks
are in `validate_port` of [`engine/src/store.c`](../engine/src/store.c), and are explained in
[disk-format.md, Geometry validation](disk-format.md#geometry-validation)):

- `program_unit_bytes` is 1, 2, 4, 8, 16 or 32, and it divides `sector_size_bytes`;
- `2 <= sector_count <= FKV_MAX_SECTORS`, which is 64 with the default capacities;
- one sector holds a full snapshot, and it also holds the largest transaction, each with the sector header;
- the chain limit is at least the reserve.

The reserve is 1 when a full snapshot and the largest transaction fit together in one sector with its
header, and 2 otherwise. The chain limit is the least of `FKV_MAX_CHAIN_SECTORS`, the data pool less 1 less
the reserve, and half the data pool, rounded up, less 1; the last term keeps the data pool more than twice
the chain limit. With the default capacities, the geometries that the boards of this repository use come
out as follows:

| Sector size | Reserve | Chain limit | Smallest accepted sector count | Refused sector counts |
|---|---|---|---|---|
| 4096 bytes | 1 | 1 at 5 sectors | 5 | 2 to 4 |
| 131072 bytes | 1 | 1 at 5 sectors | 5 | 2 to 4 |
| 2976 bytes | 2 | 2 at 7 sectors | 7 | 2 to 6 |

Every count from the smallest accepted one to 64 is accepted; the counts above 64 exceed `FKV_MAX_SECTORS`.

A geometry that is refused by `fkv_format` is refused by `fkv_worst_case_cost` as well, since both call the
same check.

## 3. Capacities

[`engine/include/flashkv/config.h`](../engine/include/flashkv/config.h) sets the capacities of the engine.
Each macro may be defined before the header is included.

| Macro | Default | Meaning |
|---|---|---|
| `FKV_MAX_KEYS` | 32 | Keys in a store |
| `FKV_MAX_KEY_BYTES` | 16 | Longest key |
| `FKV_MAX_VALUE_BYTES` | 64 | Longest value |
| `FKV_MAX_TRANSACTION_OPERATIONS` | 8 | Operations in one transaction |
| `FKV_MAX_SECTORS` | 64 | Most sectors of a port |
| `FKV_MAX_CHAIN_SECTORS` | 4 | Chain limit before a write compacts the chain |

The engine allocates no memory, so its arrays and the store structure take their size from these values.
The RAM of `struct fkv_store` grows with `FKV_MAX_KEYS`, `FKV_MAX_KEY_BYTES`, `FKV_MAX_VALUE_BYTES`,
`FKV_MAX_TRANSACTION_OPERATIONS` and `FKV_MAX_SECTORS`, and the worst-case costs of section 4 depend on the
capacities through the formulas of the protocol document. The footprint check (section 7) measures the small configuration of
`scripts/engine-footprint.sh --small-capacities`: 8 keys of up to 8 bytes, values of up to 16 bytes,
transactions of up to 2 operations and a chain limit of 2. Both boards of this repository use the default
values. Each reader task that takes snapshots also allocates a `struct fkv_snapshot`, `FKV_MAX_KEYS` entries
and their count: 2692 bytes with the default values and 228 bytes in the small configuration, as the line
`snapshot_bytes` of `scripts/engine-footprint.sh` reports.

## 4. Latency budget

`fkv_worst_case_cost` (declared in [`flashkv.h`](../engine/include/flashkv/flashkv.h)) returns, for the
geometry of a port and the configured capacities, the most erases, program calls, programmed bytes, read
calls and read bytes of four kinds of call:

- `write`: `fkv_put`, `fkv_delete` and `fkv_transaction_commit`;
- `close`;
- `open`: an open of flash that the engine wrote, which recovers by a walk from an anchor;
- `open_any_content`: an open of any flash content.

Use `open_any_content` for a budget, because its bound holds whatever the flash contains. The formulas, their
derivation and the values of the repository's geometries are in
[commit-and-recovery-protocol.md, Worst-case cost](commit-and-recovery-protocol.md#worst-case-cost); this
guide does not repeat them.

To convert the costs into time on a chip, multiply the erase count by the time of one sector erase, the
programmed bytes by the time of one programmed byte, and the read bytes by the time of one read byte, and add
the three products. The bounds assume that no flash call fails. Each sector that fails during a call adds at
most one write cost to that call (protocol derivation 5).

## 5. The FreeRTOS platform layer

The programs of `platforms/freertos/programs` run on every board of `platforms/freertos`. A board supplies
three functions and three files; the programs themselves do not change.

| Path | Contents | Shared or per board |
|---|---|---|
| `src/startup.c` | Vector table and reset handler: copies `.data`, clears `.bss` and calls `main` | shared |
| `programs/store-and-recover/main.c` | A program: a task that runs `store_recover_run` of `platforms/programs` on the board's flash, and `main`, which starts the task and the scheduler | shared |
| `programs/shared-store-tasks/shared_store_tasks.c` | A program: a sensor writer, a settings task that reads snapshots and a control task on one shared store, and `main` | shared |
| `programs/time-series-clock/main.c` | A program: a time-series store on the board's flash, whose clock restarts at 0 as a reboot does, and `main` | shared |
| `programs/recover-after-power-cut/main.c` | A program: opens the store that a power cut left on the board's flash and checks it; the power-cut runs boot it (section 7) | shared |
| `programs/sample-iot-power-cuts/main.c` | A program: the sample application with a check at each start, which the Renode power-cut run boots ([sample-iot-demo.md](sample-iot-demo.md)) | shared |
| `src/freertos_lock.c` | `freertos_lock_create`: the lock port of `fkv_open_shared`, a FreeRTOS mutex | shared |
| `src/freertos_clock.c` | `freertos_clock_start`: the time port of a time-series store, over the kernel's tick counter | shared |
| `src/semihosting.c` | `semihosting_exit`: a `bkpt 0xAB` with an application exit or a run-time error reason | shared |
| `src/memory.c` | The memory functions of the C library that the image needs | shared |
| `include/board.h` | The interface that a board implements | shared |
| `boards/<board>/console.c` | `console_init` and `console_put_string` | per board |
| `boards/<board>/` flash port source (`ram_nor_port.c`, `flash_controller_port.c` in the repository) | `board_flash_port` | per board |
| `boards/<board>/FreeRTOSConfig.h` | Clock, tick, heap and interrupt priorities of FreeRTOS | per board |
| `linker/<board>.ld` | Memory map of the image | per board |

The ESP32 board (`boards/esp32-qemu`) is an Xtensa board, built by its own script, `build-esp32-program.sh`, with
the Xtensa toolchain. Its start-up code, heap and port glue are in `xtensa-esp-idf/`, which replace the ARM files
`src/startup.c`, `src/memory.c` and `src/semihosting.c`.

### Steps for a new board

1. **Decide the flash.** Choose the sector size, the sector count and the program unit, and check them
   against section 2. The store uses every sector that the port reports, so the image must lie outside
   them. On memory-mapped flash the linker's `FLASH` region ends before the first store sector, as on the
   STM32F407 of section 6. In RAM the store is an array in the RAM section, as `ram_nor_port.c` does.
2. **Write the console.** `console_init` enables the UART. `console_put_string` writes a string and waits
   for the transmit buffer before each byte.
3. **Write the flash port.** `board_flash_port` returns the port of step 1 with the three functions. The
   erase of the port must make a sector read `0xFF` (section 1).
4. **Write `FreeRTOSConfig.h`.** Set `configCPU_CLOCK_HZ`, the tick rate, the heap size and `configPRIO_BITS`,
   and `configUSE_MUTEXES` to 1 for the lock port. The time port of a time-series store counts ticks at
   `configTICK_RATE_HZ`, and [Lock and clock](#lock-and-clock) gives the wrap of the tick counter.
   With `n` priority bits, the kernel interrupt priority is `((1 << n) - 1) << (8 - n)`, the lowest priority,
   and the highest priority that may call the kernel from an interrupt is `5 << (8 - n)`. The two boards give
   240 and 80 with 4 bits, and 224 and 160 with 3 bits.
5. **Write the linker script.** Start from `linker/mps2-an385.ld`. It defines the `FLASH` and `RAM` regions,
   the `.isr_vector` section with `KEEP`, and the symbols that `startup.c` uses: `stack_top`,
   `data_load_start`, `data_start`, `data_end`, `bss_start` and `bss_end`.
6. **Add the board to the build script.** `platforms/freertos/build-program.sh` maps each board
   name to its CPU in a `case` statement, and it exits with status 2 for a name that is not in the `case`. It
   compiles every `.c` file of `boards/<board>/` and uses the `ARM_CM3` port of FreeRTOS for every board, with
   the floating point unit off (`-mfloat-abi=soft`). A Cortex-M4 board therefore uses the Cortex-M3 port.
7. **Build and run.** `platforms/freertos/build-program.sh <board> store-and-recover` prints the path of the
   image.
   Run the image on an emulator with a script like the ones of section 7. On hardware, a debugger must handle
   the semihosting `bkpt` of the program's exit: without one, the `bkpt` raises a HardFault, and the default
   handler of the vector table loops.

The static analysis reads every source under `platforms/` with the include paths and the Cortex-M3 target of
the `mps2-an385` configuration (`PLATFORM_TIDY_FLAGS` and `PLATFORM_CPPCHECK_FLAGS` in `scripts/check.sh`). A
board whose sources need other flags adds them to those two lists.

### The Zephyr module

`platforms/zephyr` is a Zephyr module; an application adds it to `ZEPHYR_MODULES`, or to its west
manifest, and sets `CONFIG_FLASHKV`, which needs `CONFIG_FLASH_MAP`. The application opens a flash area
and gives it to `flashkv_zephyr_port_from_area` ([`flash_area_port.h`](../platforms/zephyr/include/flashkv_zephyr/flash_area_port.h)):

- each erase page of the area is one sector of the store, and the write block of its device is the
  program unit, so section 2 applies to the area's page size, page count and write block;
- the area must be a whole number of pages of one size, or the function returns
  `FLASHKV_ZEPHYR_UNSUPPORTED_GEOMETRY`;
- the port's context, a `struct flashkv_zephyr_port`, and the open area must outlive the store.

`apps/store-and-recover` adds a partition of 16 pages of 4096 bytes to the simulated flash of
`native_sim` in its devicetree overlay and runs the store-and-recover program there.

`apps/shared-store-threads` adds the same partition and runs a writer thread and a reader thread on one
shared store, which takes the lock of `flashkv_zephyr_lock_port`
([`zephyr_lock.h`](../platforms/zephyr/include/flashkv_zephyr/zephyr_lock.h)).

`apps/time-series-clock` adds the same partition and runs the time-series program on it, with the clock of
`flashkv_zephyr_clock_start` ([`zephyr_clock.h`](../platforms/zephyr/include/flashkv_zephyr/zephyr_clock.h)).

### Lock and clock

A store opened with `fkv_open_shared` takes its lock from the caller (section 1). The repository has two
lock ports:

- FreeRTOS: `freertos_lock_create` in [`freertos_lock.c`](../platforms/freertos/src/freertos_lock.c)
  creates a mutex, which raises the priority of its holder while a task of higher priority waits for it.
- Zephyr: `flashkv_zephyr_lock_port` in
  [`zephyr_lock.h`](../platforms/zephyr/include/flashkv_zephyr/zephyr_lock.h) takes a `k_mutex` that the
  caller initialises. Its `acquire` waits with `K_FOREVER` until the calling thread holds the mutex.

A time-series store stamps each record with the time that its clock port reports: a function and a
context, in `struct fkv_time_port` ([`time_port.h`](../engine/include/flashkv/time_port.h)). The time is a
monotonic stored time, not a wall-clock time. It counts the milliseconds of the clock since its base, and it
does not follow the calendar. A reboot restarts the clock at 0, so the time-series-clock program opens the
store with a clock at 0, then starts the clock again at the time of the newest record that the open read.
The records written after the restart are then not earlier than the ones before. A reboot therefore adds no
gap: the time that the device spends powered off is not counted, and the retention of a read counts the
accumulated uptime. Without the second start, an append whose time is below the newest record fails with
`FKV_OUT_OF_ORDER`.

The FreeRTOS clock is `freertos_clock_start` in [`freertos_clock.c`](../platforms/freertos/src/freertos_clock.c).
It reads `xTaskGetTickCount` and counts the ticks with `tick_clock`
([`tick_clock.h`](../platforms/programs/include/tick_clock.h)). The tick counter is 32 bits and wraps, so the
clock must be read at least once in every 2^32 ticks, which is about 49.7 days at 1000 ticks per second. The
Zephyr module has a clock port over `k_uptime_get`: `flashkv_zephyr_clock_start` in
[`zephyr_clock.h`](../platforms/zephyr/include/flashkv_zephyr/zephyr_clock.h) keeps the uptime at its start,
and its time is the base plus the uptime since then. The uptime is 64 bits, so the time does not wrap.

## 6. Worked examples

### mps2-an385 (QEMU, Cortex-M3)

- **Flash.** `ram_nor_port.c` keeps the store in the static array `ram_nor_bytes`, which holds five sectors of
  4096 bytes. The program unit is 1. A program ANDs the data into each byte, and an erase writes `0xFF`.
- **Console.** `console.c` uses the CMSDK UART0 at `0x40004000`: the data register, the state register, whose
  bit 0 is set while the transmit buffer is full, and the control register, whose bit 0 enables the
  transmitter.
- **Memory.** `mps2-an385.ld` places the image in the first megabyte of the flash alias at address 0, and the
  data and the stack in the first megabyte of RAM at `0x20000000`.
- **FreeRTOS.** 25 MHz, 3 priority bits, and 1000 ticks per second.

### stm32f407 (Renode, Cortex-M4)

- **Flash.** `flash_controller_port.c` uses chip sectors 6 to 10: five sectors of 128 KiB from `0x08040000`.
  Port sector `i` is chip sector `6 + i`. Reads go through the memory mapping. A program sets `PG` in
  `FLASH_CR`, then stores the AND of the current byte and the data, and waits for `FLASH_SR` to clear its
  busy flag. A cell of NOR flash holds that AND after a program, and Renode stores a written byte as it is, so
  the model holds the same byte as the chip. An erase sets `SER`, the sector number and `STRT` in `FLASH_CR`,
  and waits in the same way. The error flags of `FLASH_SR` are cleared by writing 1 to them. `FLASH_CR` is
  unlocked with the two keys in `FLASH_KEYR` when a program or an erase call starts, and locked again
  when that call ends.
- **Console.** `console.c` uses USART2 at `0x40004400` at 115200 baud from the 16 MHz clock that is active after
  reset (divider `0x8B`). It configures no pins, because Renode's USART model needs none.
- **Memory.** `stm32f407.ld` places the image in the first 256 KiB of flash at `0x08000000`, which are chip
  sectors 0 to 5, and the data and the stack in 128 KiB of SRAM at `0x20000000`.
- **FreeRTOS.** 16 MHz, 4 priority bits.

### esp32-qemu (Espressif QEMU fork, Xtensa LX6)

- **Flash.** `flash_port.c` keeps the store in five sectors of 4096 bytes at flash address `0x100000`, above the
  image, and the program unit is 4 bytes. The ROM functions erase by sector number and read and write through
  word-aligned buffers, so the port copies every transfer through a word-aligned staging buffer, and it splits a
  write at the 256-byte page boundaries. A program ANDs the data into the flash, as a NOR part does.
- **Console.** `console.c` prints through `esp_rom_printf`. The board has no semihosting: a run ends with a system
  reset, which QEMU reports as the end of the run with `-no-reboot`, so its result is the line that the program
  printed, not an exit status.
- **Memory.** `esp32-qemu.ld` places the code in instruction RAM from `0x40080000` and the data in data RAM from
  `0x3FFB0000`. The kernel heap takes the data RAM between the static data and the top 8 KiB, which holds the
  start-up stack.
- **FreeRTOS.** The kernel and the Xtensa port of ESP-IDF v5.5.6 on one core, with the tick at 100 Hz from the CCOUNT
  timer. The kernel heap is the first-fit allocator of `heap_first_fit.c`, which the ESP-IDF port uses in place of
  `heap_4.c` of the upstream kernel. The store task and the recovery task each have a 16384-byte stack, and each
  checks that a quarter of its stack stayed free before it prints its result
  (`platforms/programs/src/stack_margin.c`).
- **Power cut.** A build with `POWER_CUT_AFTER_OPERATIONS=<n>` traces each completed erase and program, as its
  absolute address and data, and resets the system after the operation `n`. The cut is between operations: an
  operation is either complete or not begun, so the run does not model a torn program or erase. The store
  program prints an acknowledgement after each operation that returns OK, and the recovery check finds a state of
  the workload, which the runner requires to be the state after the last acknowledged operation or after the one in
  progress (section 7).
- **Limits.** A solicited task switch (a yield) stops the run with a message, because the register window spill of a
  switch is not implemented (`core_hal.S`). The run must not yield. The start of the scheduler does not spill the
  register windows of the start-up code: nothing returns to those frames.

## 7. Running and checking

The scripts below run programs on emulators, with the program or the cut operation as the argument:

- `emulation/qemu/run-freertos-store.sh <program>` builds the mps2-an385 image of the program and runs it
  under `qemu-system-arm -M mps2-an385`. It passes when the console shows `<program>: PASS` and QEMU exits
  with status 0.
- `emulation/renode/run-freertos-store.sh <program>` builds the stm32f407 image and runs it under Renode 1.17.0 with
  [`stm32f407-store.resc`](../emulation/renode/stm32f407-store.resc). It needs `renode` on the `PATH`, or its
  path in `RENODE`, and it rejects any other version. It passes when USART2 shows the pass line and the run
  ends with the application exit reason `0x00020026`.

- `emulation/espressif-qemu/run-freertos-store.sh <program>` builds the esp32-qemu image of the program and runs it
  under `qemu-system-xtensa -M esp32`, on a copy of the image. It needs `xtensa-esp32-elf-gcc`, `python3` and
  `qemu-system-xtensa` on the `PATH`, and the ESP-IDF tree that `scripts/fetch-esp-idf.sh` checks out. It passes when
  the console shows `<program>: PASS` and QEMU ends with status 0 at the reset that ends the program (`-no-reboot`).
  The 60-second timeout is only a guard. The check step `espressif_qemu` runs it for `store-and-recover`. This step is local only: the CI
  workflow does not name it, because CI does not install the Espressif toolchain or the QEMU fork.
- `emulation/espressif-qemu/run-power-cut.sh <operation> <expected>` builds the store-and-recover program with a
  power cut after the erase or program operation `<operation>`, boots it, and checks the cut in three steps. First,
  `check-flash-trace.py` replays the traced operations on the initial image and requires the flash file to match the
  replay byte for byte. Second, the cut run prints `store-and-recover: acknowledged operation <n>` after each operation
  that returns OK, and the recovery program `recover-after-power-cut`, booted on that flash, must find the state after
  the last acknowledged operation or after the one in progress. Third, the count it prints must equal `<expected>`.
  The check step runs operation 11 (expected 0, after the format), operation 33 (expected 7, inside the eighth
  operation) and operation 61 (expected 12, inside the close).

`platforms/zephyr/run-native-sim.sh <application> <name>` builds a Zephyr application for
`native_sim/native/64` with the module and runs it; it passes when the output shows `<name>: PASS` and
the process exits with status 0.

`scripts/check.sh` runs these steps, which concern a port:

| Step | What it checks |
|---|---|
| `qemu` | The programs `store-and-recover`, `shared-store-tasks` and `time-series-clock` of `platforms/freertos` pass on QEMU |
| `renode` | The `store-and-recover` and `shared-store-tasks` programs pass on Renode, and the sample application records its cycles across random power cuts |
| `zephyr` | The tests of the flash area port, the lock port and the clock port, and the store-and-recover, shared-store-threads and time-series-clock programs, pass on `native_sim`, and clang-tidy and cppcheck report nothing in the Zephyr sources |
| `espressif_qemu` | The ESP32 sources pass cppcheck and clang-tidy, the store-and-recover program passes on the ESP32 board of Espressif's QEMU fork, and power cuts after operations 11, 33 and 61 each leave a flash file that replays byte for byte and a store that the recovery program matches to a state of the workload (0, 7 and 12 operations). Local only: not run by CI |
| `zephyr_prefix_trees` | The regression targets that replay a store of a pinned Zephyr tree pass, each built with that tree and its NVS store: `regressions.zephyr_nvs.preloaded_torn_erase` with `zephyr-at-50ed105d`, `regressions.zephyr_nvs.resident_torn_erase` with `zephyr-at-c387a0dd`, `regressions.zephyr_nvs.collection_preload_probe` with `zephyr-at-c200ff1e` and with `zephyr-at-1c128d59`, and `regressions.zephyr_nvs.collection_program_cut_probe` with `zephyr-at-004296ca`. Local only: not run by CI, which does not fetch these trees (`update = none`, see [third-party](third-party.md)) |
| `powercut` | Three seeded power cuts on QEMU each recover the state of the last acknowledged operation or of the one in progress |
| `footprint` | The engine, compiled for Cortex-M3 with `-Os`, stays within 16384 bytes of ROM and 6144 bytes of RAM, where the RAM is the context of the key-value store, the context of the time-series store and the deepest stack of their public calls, and no function recurses ([engine-footprint.sh](../scripts/engine-footprint.sh)) |
| `misra` | The engine sources pass the MISRA C:2012 addon of cppcheck, except for rules 8.7, 12.1 and 15.5 ([misra-deviations.md](misra-deviations.md)) |
| `tidy`, `cppcheck` | Every source under `platforms/`, with the flags of the `mps2-an385` configuration (section 5) |

`bash scripts/check.sh qemu renode` runs the two emulator steps; `bash scripts/check.sh` runs every step.

## 8. Scope

This guide covers the engine's flash port and the platform layer. It does not cover the behaviour of a chip
under power loss. The power cuts of the `powercut` step run the program on a model of the flash, and the
fault models of the simulator are stated in [fault-model.md](fault-model.md).
