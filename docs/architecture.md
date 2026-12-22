# Architecture

## Modules

| Module | Directory | Responsibility | Depends on |
|---|---|---|---|
| `flashkv` | `engine` | Storage engine: sector and record formats, transactions, recovery, values kept in RAM. `src/store.c` holds the public API, `src/store_lock.c` the caller's lock of a store opened with `fkv_open_shared`, which guards the entries and the open flag, `src/store_log.c` the writes to the log and compaction, `src/anchor.c` the anchor record format and `src/anchor_log.c` the anchor sectors (their scan and their appends), `src/sector_allocation.c` the chain limit and the cyclic choice of sectors, `src/worst_case_cost.c` the most flash work of a write, a close and an open (`fkv_worst_case_cost`), `src/recovery.c` recovery on open, `src/format.c` the sector header and record formats, `src/sector_table.c` the table of sector headers, `src/entries.c` the entries in RAM, `src/snapshot.c` the snapshots that copy them for a reader, `src/iterator.c` the prefix and range iteration over the entries of a store or a snapshot, `src/codec.c` little-endian fields and byte copies, `src/crc32c.c` the checksum. Depends on no other module | none |
| `freertos` | `platforms/freertos` | RTOS platform of the engine. `src/` holds the board-independent part: the vector table, the memory functions, the semihosting exit, the mutex lock port of a shared store (`freertos_lock.c`) and the time port of a time-series store over the kernel's tick counter (`freertos_clock.c`). Each program has its tasks and its `main` in `programs/<program>/`: `store-and-recover` runs the program of `platform_programs` in a task; `shared-store-tasks` runs a sensor writer, a settings task that reads snapshots and a high-priority control task on one store opened with `fkv_open_shared`, and checks every value that the readers see. `time-series-clock` writes and reads back a time-series store on the board's flash, with its clock restarted at 0 as a reboot does and then rebased on the newest record. Each board has its console, its flash port and its FreeRTOS configuration in `boards/<board>/`, and its linker script in `linker/<board>.ld`. The steps for a new board are in [porting-guide.md](porting-guide.md). `build-program.sh` builds one program for one board. Board `mps2-an385`: the ARM MPS2 AN385 board of QEMU, with a RAM flash port. Board `stm32f407`: the STM32F407 of Renode, whose flash port uses sectors 6 to 10 through the flash interface registers | `flashkv`, `platform_programs`, FreeRTOS-Kernel |
| `platform_programs` | `platforms/programs` | The programs that every RTOS platform runs, independent of the RTOS. `src/store_recover.c` writes, closes, reopens and checks a store on the flash port it is given, prints its result through a function it is given, and returns its status; `src/decimal_text.c` writes a 32-bit number as decimal text for the console; `src/stack_margin.c` tells whether a task kept a quarter of its stack free; `src/tick_clock.c` gives the time in milliseconds of a clock on a 32-bit tick counter that wraps; `src/shared_store_checks.c` holds the checks of the shared-store programs; `src/time_series_program.c` is the program that writes a time series, opens it again after a reboot and reads every record back. The host tests run the store-and-recover program, the time-series program and the shared-store checks on flashsim, and the decimal text, the stack margin and the tick clock on the host | `flashkv` |
| `sample_iot` | `demo/sample_iot` | The sample IoT application on the engine's public API: periodic sensor readings under `sensor/`, device settings under `setting/` and an event every fourth sample under `event/`. Its demo program `sample_iot_demo` (`src/sample_iot_main.c`) runs the application on flashsim, closes the store and reopens it, and prints what the store holds. [sample-iot-demo.md](sample-iot-demo.md) | `flashkv` (the demo program also `flashkv_kv` and `flashsim`) |
| `unstable_bit_compare` | `demo/unstable_bit` (`src/unstable_bit_compare.c`) | The comparison of the unstable-bit demo: the default campaign of the scan for one seed and geometry on FlashDB and on the flashkv engine, with the counts of each and the violating FlashDB records kept whole (`unstable_bit_compare`) | `scan`, `flashdb_scan_target`, `flashkv_scan_target` |
| `unstable_bit_demo` | `demo/unstable_bit` (`src/unstable_bit_demo.c`) | The unstable-bit demo program: prints the comparison, the violating FlashDB records by cut and rule, and a detailed replay of the FlashDB torn program at cut 156 ([unstable-bit-demo.md](unstable-bit-demo.md)) | `unstable_bit_compare`, `scan` |
| `zephyr` | `platforms/zephyr` | The engine as a Zephyr module (`zephyr/module.yml`, `CMakeLists.txt`, `Kconfig`): option `CONFIG_FLASHKV` compiles the engine and the flash area port, `src/flash_area_port.c`, which gives the engine a flash area of Zephyr's flash map, one sector per erase page; `CONFIG_FLASHKV_PROGRAMS` adds `platform_programs`. `apps/store-and-recover` runs the store-and-recover program on a partition of the simulated flash of `native_sim`. `src/zephyr_lock.c` is the lock port of `fkv_open_shared` over a `k_mutex` (`flashkv_zephyr_lock_port`). `apps/shared-store-threads` runs a writer thread and a reader thread on one shared store on the same flash, and checks every value that the reader sees. `src/zephyr_clock.c` is the time port over `k_uptime_get` (`flashkv_zephyr_clock_start`), and `apps/time-series-clock` runs a time-series store on the same flash with that clock. `run-native-sim.sh` builds a Zephyr application of the repository for `native_sim/native/64` with the module and runs it; the tests of the port are such an application, in `tests/platforms/zephyr/flash_area_port`, the tests of the lock port in `tests/platforms/zephyr/lock_port`, and the tests of the clock port in `tests/platforms/zephyr/clock_port` | `flashkv`, `platform_programs`, Zephyr |
| `qemu` | `emulation/qemu` | Runs the programs of `platforms/freertos` (`store-and-recover`, `shared-store-tasks` and `time-series-clock`) on the ARM MPS2 AN385 board of QEMU, with the engine and FreeRTOS built for it (`run-freertos-store.sh`). The seeded power-cut campaign (`run-power-cut.sh`) runs the bare-metal programs of `power-cut/` on the same board with a file flash, a host cut plugin built against the vendored QEMU plugin header, and the checker `check_recovered.py` | `freertos`, `flashkv`, `third_party/qemu-headers` |
| `renode` | `emulation/renode` | Runs the programs of `platforms/freertos` on the STM32F407 board of Renode 1.17.0 (`run-freertos-store.sh`), and the sample application with random power cuts (`run-sample-iot-power-cuts.sh`), with the platform script `stm32f407-store.resc`, which adds a semihosting handler and writes USART2 to a file | `freertos`, `flashkv`, `sample_iot` |
| `freertos_esp32` | `platforms/freertos/xtensa-esp-idf` | The ESP32 side of the FreeRTOS platform for the Xtensa LX6 core: the reset entry (`reset.S`), the core routines of the Xtensa port (`core_hal.S`), the C start (`start.c`), the kernel heap (`heap_first_fit.c`, a first-fit allocator with no RTOS dependency and host tests, and `freertos_heap.c`, which gives it to the kernel), the port hooks (`port_hooks.c`) and the compatibility headers that replace the ESP-IDF headers the sparse checkout leaves out (`compat/`). `boards/esp32-qemu/` holds the console and end of run (`console.c`) and the flash port over the ROM SPI flash functions (`flash_port.c`); `linker/esp32-qemu.ld` is its memory map, and `build-esp32-program.sh` builds one program. The kernel and its Xtensa port come from `third_party/esp-idf` | `flashkv`, `platform_programs`, `third_party/esp-idf` |
| `espressif_qemu` | `emulation/espressif-qemu` | Runs the store-and-recover program of `platforms/freertos` on the ESP32 board of Espressif's QEMU fork, `qemu-system-xtensa -M esp32` (`run-freertos-store.sh`), with the image writer `write-flash-image.py`. A power cut after a chosen flash operation (`run-power-cut.sh`) leaves a flash file; `check-flash-trace.py` replays the traced operations and compares the file byte for byte, and the recovery program `platforms/freertos/programs/recover-after-power-cut` checks the store against the workload. This step is local only: the CI workflow does not name it ([porting-guide.md](porting-guide.md), section 7) | `freertos_esp32`, `flashkv`, `platform_programs` |
| `choice` | `harness/choice` | Source of every nondeterministic decision; records and replays choice sequences. Its drivers are the seeded random driver, which records its picks or, for long runs, records none, the replay driver, the prefix driver, the prefix driver with one answer for a bound (`choice_create_prefix_with_answer_for_bound`), which answers every pick of that bound with one value and takes the other picks from the prefix, and the bound-table driver, which answers each pick by its bound from a table | none |
| `jsonl` | `harness/jsonl` | JSON Lines record builder: UTF-8 checked strings, escaping, placement checks, one-line output | none |
| `flashsim` | `harness/flashsim` | NOR flash model, chip profile, board profiles (`src/board.c`), timing, erase counters, program pages, endurance and the end-of-life choice (`src/end_of_life.c`), fault injection, resolution at first access with the settling of its read unstable bytes (`src/resolution.c`), the program capture that stores a program request with the device state before it and replays it from a restored copy (`src/program_capture.c`), the state digest and the byte-state query (`src/byte_state.c`), flash operation records and image files, and the replay of a trace of flash operations on a device (`src/trace_parse.c` reads one `flash_operation` record, `src/trace_replay.c` applies a trace, and `src/trace.c` writes the `flash_operation` and `trace_replay_result` records) | `jsonl`, `choice` |
| `kvapi` | `harness/kvapi` | Common key-value interface implemented by every store under test, and the optional maintenance table (collection, transactions, snapshots) of the stores that have those operations (header only) | none |
| `refmodel` | `harness/refmodel` | In-memory reference store and its tracked key universe | `kvapi` |
| `workload` | `harness/workload` | Seeded operation sequences, basic (get, put, delete) or mixed with restarts, collections, snapshot checks and transactions, and self-describing values | `choice` |
| `comparison` | `harness/comparison` | Cross-library comparison: the standard configuration (`src/report.c`), the device and library instance of one run (`src/session.c`), the measured run with its steps (`src/measured_run.c`), the cut and recovery at 16 positions and the recovery progress under repeated interruption (`src/recovery.c`), the capacity (`src/capacity.c`), the endurance measure (`src/endurance.c`) with the model of a key (`src/endurance_model.c`) and its record (`src/endurance_record.c`), the flashkv bound (`src/flashkv_bound.c`) and its record (`src/flashkv_bound_record.c`), the arithmetic of the measures (`src/cut_position.c`, `src/statistics.c`) the oracle check of the final recovery of a progress measure (`src/progress_oracle.c`) with its record (`src/progress_oracle_record.c`), and the other `comparison_*` JSON Lines records (`src/record.c`, `src/progress_record.c`) | `choice`, `flashkv`, `flashsim`, `jsonl`, `kvapi`, `oracle`, `refmodel`, `scan`, `workload` |
| `double_read` | `harness/double_read` | The double-read checker of a deferred run. From the run's flash operations after its torn program, and the byte-state query of `flashsim`, it reports four events on the bytes of that program: a byte with unstable bits read again by one library instance or by a later one, and a program over a byte that still holds unstable or deferred bits or that no read has covered since the cut (`src/double_read.c`); `src/record.c` writes its `double_read_event` and `double_read_site` records | `flashsim`, `jsonl` |
| `call_stack` | `harness/call_stack` | The capture of the calling thread's return addresses in the executable's code, as offsets from the start of its image, for the GNU C library on a position-independent executable; `analysis/call_sites.py` resolves them to function names with `addr2line` | none |
| `oracle` | `harness/oracle` | Durability rules, each with one check function: `src/oracle.c` holds the checks and the judgement of one key, and `src/observation.c` the single read of every tracked key that the cut and group checks compare with both states | `kvapi`, `refmodel` |
| `scan` | `harness/scan` | Power-cut scan campaigns, run against a `struct scan_target`, and their `scan_result` JSON Lines records. `src/scan.c` holds the campaign and its public API, `src/case.c` the case lifecycle, `src/case_checks.c` the checks of a case's state (the state rule, the second cold mount and the write probe), `src/fault_cases.c` the cut cases and the nested recovery case, `src/weak_sector.c` the weak-sector case, `src/record.c` the `scan_result` record, `src/replay.c` the replay of one case (`scan_replay_case`), `src/deferred_case.c` the deferred torn-program case with its checkpoint, which can settle the read unstable bytes of the device (`scan_run_deferred_case`), and its operation watch, which reports each flash operation of the run with the number of the library instance that made it (`scan_run_deferred_case_watched`), the cut state that the runs of one cut share (`scan_deferred_cut_create`, `scan_deferred_cut_run`), and the program targets (`scan_list_program_targets`), `src/degradation_case.c` the degradation case of one program operation, run with the read value 0 or 1 (`scan_run_degradation_case`), `src/degradation_record.c` its `degradation_result` record, `src/degradation_campaign.c` the campaign over the program operations (`scan_run_degradation_campaign`), `src/preload.c` the preload plan (`scan_plan_preload`), `src/sample.c` the budget-matched sampling of a torn-program cut (`scan_sample_cut`), whose per-byte samples share one cut state, `src/sample_record.c` its `sample_result` record, `src/workload_run.c` the measured and the cut runs of a multi-key workload, `src/workload_sample.c` the random cut sampling on it (`scan_run_workload_sampling`) and `src/workload_record.c` its `workload_sample_result` record, `src/nested_sweep.c` the sweep over nested cuts (`scan_run_nested_sweep`) and `src/residency.c` the marks of the sectors that hold resident keys | `jsonl`, `choice`, `flashsim`, `kvapi`, `workload`, `refmodel`, `oracle` |
| `maintenance` | `harness/maintenance` | The mixed workload of restarts, collections, snapshot checks and transactions run on one library through its maintenance table, against a reference model: the run (`src/run.c`, `maintenance_run`), the executor of the stream's operations (`src/executor.c`), the transactions (`src/transaction.c`), the checks and the model helpers (`src/checks.c`), the `maintenance_result` record (`src/record.c`), and the sampled cuts of the workload (`maintenance_run_sampling` and `maintenance_run_sample` in `src/sample.c`) with the measured run (`src/measure.c`), the models of the interrupted step (`src/models.c`) and the checks of the recovered store (`src/recovery.c`) | `choice`, `flashsim`, `jsonl`, `kvapi`, `oracle`, `refmodel`, `scan`, `workload` |
| `explore` | `harness/explore` | Lazy discovery driver: the depth-first walk over the choices of a deferred case (`src/sequence.c`, `src/case.c`), with the run watch of `explore_case_watched` that reports each run and its flash operations (without a watch, the runs of a case share one cut state), the checkpoint state set and its pruning (`src/state_set.c`), the campaign over the program operations (`src/campaign.c`) with the progress lines and the status file that it writes while it runs (`src/progress.c`), and the `explore_result` record (`src/record.c`), which `src/result_line.c` reads back | `scan`, `choice`, `jsonl` |
| `shrink` | `harness/shrink` | Shortening of a violating choice sequence: the shortening algorithm (zeroing, windows, trimming) over a replay callback (`src/shrink.c`) and the callback that replays a scan case (`src/scan_case.c`) | `scan` |
| `double_read_scan` | `harness/double_read_scan` | The double-read checker on deferred runs of scan cases. `src/run_log.c` keeps the checker and the events of one run, each with the call stack at the event. `src/double_read_scan.c` runs one case once (`double_read_scan_run`) and, after the run, writes its `double_read_event` records with the choices that the run took. `src/campaign.c` explores every program operation of the update with the checker on each run (`double_read_scan_run_campaign`) and writes each case's `explore_result` record, then its `double_read_site` records, which `src/site_table.c` gathers by event kind and call stack | `double_read`, `call_stack`, `scan`, `explore`, `choice` |
| `littlefs_kv` | `adapters/littlefs` | LittleFS on flashsim, exposed through `kvapi` | `flashsim`, `kvapi`, LittleFS |
| `littlefs_scan_target` | `adapters/littlefs` (`src/scan_target.c`) | Scan target that runs LittleFS for `scan` | `littlefs_kv`, `scan` |
| `littlefs_in_place_scan_target` | `adapters/littlefs` (`src/scan_target.c`) | Scan target that runs LittleFS with in-place puts for `scan` | `littlefs_kv`, `scan` |
| `littlefs_cross_pair_scan_target` | `adapters/littlefs` (`src/scan_target.c`) | Scan target that runs LittleFS with puts that rename across two metadata pairs for `scan` | `littlefs_kv`, `scan` |
| `flashdb_kv` | `adapters/flashdb` | FlashDB key-value database in FAL mode on flashsim, exposed through `kvapi` | `flashsim`, `kvapi`, `flashdb_vendor` |
| `flashdb_scan_target` | `adapters/flashdb` (`src/scan_target.c`) | Scan target that runs FlashDB for `scan` | `flashdb_kv`, `scan` |
| `easyflash_kv` | `adapters/easyflash` | EasyFlash environment store on flashsim, exposed through `kvapi`; one live store per process, and a start zeroes the library's state | `flashsim`, `kvapi`, `easyflash_vendor` |
| `easyflash_scan_target` | `adapters/easyflash` (`src/scan_target.c`) | Scan target that runs the EasyFlash environment store for `scan`; one instance is live at a time, so the scanner holds one per process | `easyflash_kv`, `scan` |
| `spiffs_kv` | `adapters/spiffs` | SPIFFS file system used as a key-value store on flashsim, exposed through `kvapi` | `flashsim`, `kvapi`, `spiffs_vendor` |
| `flashkv_kv` | `adapters/flashkv` | Binds a flashsim device that reads single bytes to the engine's flash port (`flashkv_port_from_device`) and exposes the engine through `kvapi` | `flashsim`, `kvapi`, `flashkv` |
| `flashkv_scan_target` | `adapters/flashkv` (`src/scan_target.c`) | Scan target that runs the flashkv engine for `scan` | `flashkv_kv`, `scan` |
| `spiffs_scan_target` | `adapters/spiffs` (`src/scan_target.c`) | Scan target that runs SPIFFS for `scan` | `spiffs_kv`, `scan` |
| `zephyr_nvs_flash` | `adapters/zephyr_nvs` (`src/flash_device.c`) | The Zephyr flash driver calls that NVS makes, on a flashsim device, and the compatibility headers (`compat/`) for the Zephyr headers NVS includes | `flashsim` |
| `zephyr_nvs_kv` | `adapters/zephyr_nvs` | Zephyr NVS on flashsim, exposed through `kvapi` | `flashsim`, `kvapi`, `zephyr_nvs_flash`, `zephyr_nvs_vendor` |
| `zephyr_nvs_scan_target` | `adapters/zephyr_nvs` (`src/scan_target.c`) | Scan target that runs Zephyr NVS for `scan`; its store maps each key to the NVS id | `zephyr_nvs_kv`, `scan` |
| `zephyr_settings_flash` | `adapters/zephyr_settings` (`src/settings_flash.c`) | The Zephyr flash-area and device calls that the settings subsystem makes, on a flashsim device, and the compatibility headers (`compat/`) for the Zephyr headers that the subsystem includes | `flashsim` |
| `zephyr_settings_kv` | `adapters/zephyr_settings` | Zephyr settings over its FCB backend, exposed through `kvapi` | `flashsim`, `kvapi`, `zephyr_settings_flash`, `zephyr_settings_vendor` |
| `zephyr_settings_scan_target` | `adapters/zephyr_settings` (`src/scan_target.c`) | Scan target that runs Zephyr settings for `scan`; its store maps each four-byte key to a settings name | `zephyr_settings_kv`, `scan` |
| `zms_flash` | `adapters/zms` (`src/flash_device.c`) | The Zephyr flash driver calls that ZMS makes, on a flashsim device, and the compatibility headers (`compat/`) for the Zephyr headers ZMS includes | `flashsim`, `kvapi` |
| `zms_kv` | `adapters/zms` | Zephyr ZMS on flashsim, exposed through `kvapi` | `flashsim`, `kvapi`, `zms_flash`, `zms_vendor` |
| `zms_scan_target` | `adapters/zms` (`src/scan_target.c`) | Scan target that runs Zephyr ZMS for `scan`; its store passes each key to ZMS as its 32-bit id | `zms_kv`, `scan` |
| `esp_idf_nvs_partition` | `adapters/esp_idf_nvs` (`src/partition.c`) | The partition calls of ESP-IDF that NVS makes, on a flashsim device, and the compatibility headers (`compat/`) for the ESP-IDF headers that NVS includes | `flashsim` |
| `esp_idf_nvs_kv` | `adapters/esp_idf_nvs` | ESP-IDF NVS on flashsim, exposed through `kvapi`; each key is stored under its hexadecimal name | `flashsim`, `kvapi`, `esp_idf_nvs_partition`, `esp_idf_nvs_vendor` |
| `esp_idf_nvs_scan_target` | `adapters/esp_idf_nvs` (`src/scan_target.c`) | Scan target that runs ESP-IDF NVS for `scan`; its store is the adapter's store, so each four-byte key has its hexadecimal name | `esp_idf_nvs_kv`, `scan` |
| `levelx_kv` | `adapters/levelx` (`src/flash_driver.c`, `src/levelx_kv.c`) | The LevelX NOR flash manager on flashsim, with its flash driver, exposed through `kvapi`; each four-byte key is one logical sector | `flashsim`, `kvapi`, `levelx_vendor` |
| `levelx_scan_target` | `adapters/levelx` (`src/scan_target.c`) | Scan target that runs LevelX for `scan`; its store keeps the low 29 bits of each key as the logical sector number | `levelx_kv`, `scan` |

Each module is one CMake library target. A dependency exists only when it is listed in the
module's `DEPENDS` argument; the table above and the CMake files state the same graph, and the graph
has no cycles.

## Rules

- `choice` is the only source of nondeterminism. No module calls `rand`, reads a clock, or
  depends on pointer values or unordered iteration. Of the platforms, only the two time ports
  read a clock: `freertos_clock.c` reads the kernel's tick counter and `zephyr_clock.c` reads `k_uptime_get`.
  The engine gets its times through an `fkv_time_port`.
- Chip behaviour lives behind `struct fsim_profile`. The rest of the simulator does not branch on
  the profile.
- Durability rules live only in `oracle`. Tests and the scanner call them and never restate them.
- Workloads use only `kvapi`. A storage library joins the harness through one adapter.
- `third_party/` is compiled as-is; compatibility code lives in the adapter.
- The project is C11. The one exception is the NVS component of ESP-IDF, which is written in C++:
  `adapters/esp_idf_nvs/CMakeLists.txt` is the only CMake file that enables the C++ compiler, and only
  the third-party sources of its `esp_idf_nvs_vendor` target are compiled as C++, with the standard
  and flags of the ESP-IDF host build. The adapter, its flash shim and its tests are C11 under the
  project flags and call only the C interface of `nvs.h` and `nvs_flash.h`. The executables stay C
  programs, linked by the C compiler with the runtime libraries that the C++ compiler names
  (`CMAKE_CXX_IMPLICIT_LINK_LIBRARIES`).
- No module keeps mutable global state, with six exceptions. Three are a single static binding each, because
  the interface that each serves passes no context pointer. The FlashDB adapter keeps a binding to its
  live adapter, because FAL calls the flash operations without a context pointer; a second
  `flashdb_kv_create` while one adapter is alive returns `BUSY`. The traced scan target of
  `tools/scan_cli_trace.c` keeps a binding to its recorder, because the functions of
  `struct scan_target` take no context; a second `scan_cli_trace_begin` while one recorder is bound
  returns `BUSY`. The partition shim of the ESP-IDF NVS adapter keeps a binding to its bound device,
  because NVS finds its partition with `esp_partition_find_first`, which takes no context; a second
  `esp_idf_nvs_partition_bind` while a device is bound returns `BUSY`.
  The fourth exception is host-only: `scripts/footprint/heap_wrap.c` keeps its allocation counters at file scope,
  because `malloc`, `calloc`, `realloc`, `free` and the C++ `operator new` and `operator delete` take no context
  pointer. The counters are the only state of that file, and no engine, adapter or harness code calls it.
  The fifth is host-only too: `tools/measure_heap.c` keeps the target and the store of the library under
  measurement in one static binding, because the functions of `struct scan_target` take no context pointer. The
  program measures one library per process.
  The sixth is the flash driver of the Zephyr settings adapter (`adapters/zephyr_settings/src/settings_flash.c`):
  it keeps a binding to its bound device, because the settings subsystem opens its flash areas with
  `flash_area_open`, which takes no context pointer. A second `zephyr_settings_kv_create` while one adapter
  is alive returns `BUSY`.
- A scan target with a static binding sets `static_binding` in `struct scan_target`. Such a target may
  also release its binding with `suspend`, and bind a released instance again with `resume`. A suspended
  instance keeps its library state, so the nested sweep (`scan_run_nested_sweep`) runs a second instance
  while the warm one is suspended. The FlashDB target does this, and the sweep refuses a target that has a
  static binding and no `suspend`.
- Each CRC32C has one owner and one purpose: the engine's (`engine/src/crc32c.c`) checks its sector
  headers and records, the SPIFFS adapter's (`adapters/spiffs/src/crc32c.c`) checks its slot
  records, and `flashsim`'s checks its saved images. None of them is shared, so the engine depends
  on no other module.
- Each FNV-1a digest has one owner and one purpose: `flashsim`'s state digest
  (`harness/flashsim/src/state_digest.c`) identifies the flash state, and `explore`'s state key
  (`harness/explore/src/state_set.c`) identifies a checkpoint state. Neither is shared.

## Directory conventions

A module directory has the same shape everywhere:

```
<group>/<module>/
  CMakeLists.txt            tornwrite_add_module(<module> SOURCES ... DEPENDS ...)
  include/<module>/*.h      public API, included as <module>/<header>.h
  src/*.c                   implementation and private headers
```

- `harness/` holds host-side simulation and checking modules.
- `adapters/<library>/` holds one adapter per storage library; its target is `<library>_kv`.
- `tools/` holds command-line programs; each keeps only argument parsing and output, and calls
  modules for everything else. The argument helpers the scan tools share are in `tools/scan_cli.c`,
  and the traced scan target with which `replay_scan` records the flash operations of a case is in
  `tools/scan_cli_trace.c`.
- `tests/<group>/<module>/test_<topic>.c` tests one module topic and is registered in
  `tests/CMakeLists.txt` with `tornwrite_add_test(<module>.<topic> ...)`. The engine's tests
  are in `tests/engine/` under the name `engine.<topic>`, and the tests that replay recorded
  power-cut cases of a library are in `tests/regressions/<library>/` under
  `regressions.<library>.<topic>`.
- `tests/CMakeLists.txt` also builds the engine's sources a second time as
  `flashkv_small_capacities`, with capacities other than the defaults of `flashkv/config.h`.
  The adapters keep the defaults, so only `engine.configured_capacities`, which reaches flashsim
  through a port of its own, links it.
- A scan target is the module `<library>_scan_target` in `adapters/<library>/src/scan_target.c`.
- The `known_preload` field of `struct scan_target` is optional. A target that sets it names the plain
  preload plan of one workload seed (`struct scan_known_preload`). For that seed, on a config without
  resident keys, `scan_plan_preload` returns the named filler put count without measuring every count
  from 0; for any other seed, or with resident keys, it searches as it does for every target without the
  field. The zephyr_settings target sets it for seed `0x20261018`, and its test pins the count.
- `tests/input_generator.h` is the SplitMix64 generator of the generated-input tests. Those tests
  draw their inputs from it and never from `choice` or `workload`.
- `tests/flash_image/flash_image_bit_flip.h` is a test tool that inverts one stored bit of a
  flashsim device through an image round trip. It is not a fault model: `docs/fault-model.md` lists
  the modelled faults.
- `docs/` holds one specification per interface, format or rule set.
- `formal/` holds the TLA+ specifications, one per protocol, and `formal/run-model-check.sh`, which
  runs TLC on a specification with the constants given on its command line. Nothing in the build or
  in `scripts/check.sh` reads it. The README gives the command.
- A new top-level directory is added only for a new kind of component, together with an entry in
  the README layout.

## Naming

| Item | Convention | Example |
|---|---|---|
| Directory, module, CMake target | lower case, words joined by `_` inside code targets, by `-` in document names | `flashsim`, `littlefs_kv`, `flash-image-format.md` |
| Public symbol | module prefix, then object, then action | `fsim_device_create`, `ref_model_get` |
| Type | `struct <prefix>_<noun>`, `enum <prefix>_<noun>` | `struct fsim_geometry` |
| Enum constant, macro | upper case with the module prefix | `FSIM_STATUS_POWER_CUT` |
| Unit in a name | spelled out as a suffix | `sector_size_bytes`, `erase_ns_per_sector` |
| Test file | `test_<topic>.c` | `test_torn_ops.c` |
| Test function | `test_<unit>_<expected_behavior>` | `test_program_does_not_settle_an_unstable_bit` |
| CTest name | `<module>.<topic>` | `flashsim.torn_ops` |
| Tool | verb and object | `run_scan`, `replay_scan`, `run_exploration`, `replay_exploration`, `find_preload_plan`, `sample_cuts`, `sample_workload_cuts`, `replay_trace`, `shrink_choices`, `run_comparison`, `measure_recovery_progress`, `trace_recovery_progress`, `measure_heap`, `check_double_reads`, `explore_double_reads`, `run_degradation`, `run_maintenance`, `replay_maintenance`, `run_nested_sweep`, `run_endurance` |

Module prefixes: `jsonl_`, `choice_`, `fsim_`, `kv_`, `ref_`, `wl_`, `oracle_`, `scan_`, `explore_`,
`shrink_`, `lfs_kv_`,
`flashdb_kv_`, `easyflash_kv_`, `spiffs_kv_`, `flashkv_` (the engine's adapter), `zephyr_nvs_`, `zephyr_settings_`, `zms_`,
`esp_idf_nvs_partition_`, `esp_idf_nvs_kv_`, `levelx_kv_`, `levelx_flash_` and `fkv_` (the engine). The scan targets are `littlefs_scan_target`, `littlefs_in_place_scan_target`, `littlefs_cross_pair_scan_target`, `flashdb_scan_target`, `spiffs_scan_target`,
`flashkv_scan_target`, `zephyr_nvs_scan_target`, `zephyr_settings_scan_target`, `zms_scan_target`, `esp_idf_nvs_scan_target` and `levelx_scan_target`, and the shared argument helpers of the scan tools use `scan_cli_`. The
compatibility headers in `adapters/zephyr_nvs/compat` and `adapters/zms/compat` keep the names of the Zephyr headers and
interfaces they replace. The ZMS flash driver defines those calls under the prefix `zms_flash_device_`, and its
`zephyr/drivers/flash.h` maps Zephyr's names to them, so that ZMS and Zephyr NVS link into one program. The settings adapter's headers in `adapters/zephyr_settings/compat` rename its flash names under
`zephyr_settings_flash_`, for the same reason. The compatibility headers in `adapters/esp_idf_nvs/compat` keep the names of the ESP-IDF headers, and the
partition shim defines the ESP-IDF partition calls under their ESP-IDF names (`esp_partition_`).

Names describe what a thing is or does. They never carry a sequence number, a work stage, a
version word such as `new`, `old`, `final` or `fixed`, or the name of a person or tool. Format
versions are written `v1`, `v2`, … and belong to the format, not to the file name of the code.
