# flash-durability

A host-side harness that simulates NOR flash under power loss and checks embedded storage
libraries against an independent reference model. Every nondeterministic decision (cut point,
partial-operation outcome, unstable-bit value) goes through one choice interface, so each scan case
is recorded and replayed exactly.

## Layout

```
engine/             the flashkv storage engine: formats, transactions and recovery, no dependency on other modules
harness/            simulator and checking infrastructure, one module per directory
  choice/           choice drivers: seeded random, replay of a recorded sequence
  jsonl/            JSON Lines record builder used by every record writer
  flashsim/         NOR flash model, board profiles with program pages and end-of-life failures, fault injection, flash operation records, flash image files
  kvapi/            common key-value interface (header only)
  refmodel/         in-memory reference key-value model
  workload/         seeded workload generator with self-describing values
  oracle/           durability rules checked after every recovery
  scan/             power-cut scan campaigns and their scan_result records
  explore/          lazy discovery driver: depth-first exploration of deferred cases and their explore_result records
  shrink/           shortening of a violating choice sequence by zeroing its draws
adapters/           one directory per storage library, binding it to flashsim and kvapi
  easyflash/
  esp_idf_nvs/
  flashdb/
  flashkv/
  levelx/
  littlefs/
  spiffs/
  zephyr_nvs/
  zephyr_settings/
  zms/
tools/              command-line programs built on the harness: scan, exploration and degradation runs, their replays, trace replay and choice shrinking
platforms/          RTOS ports of the engine: the programs every platform runs, FreeRTOS with its boards, and the Zephyr module
demo/              Demo programs: the sample IoT application on the engine's public API ([sample-iot-demo.md](docs/sample-iot-demo.md)) and the unstable-bit demo ([unstable-bit-demo.md](docs/unstable-bit-demo.md))
emulation/          QEMU and Renode scripts that run the FreeRTOS programs and the power-cut campaign
analysis/           Python readers of the result records: the comparison tables and pgfplots charts
tests/              Unity tests; the tree mirrors the source tree
formal/             TLA+ model of the anchor protocol, and the script that checks it with TLC
docs/               specifications of the interfaces, formats and rules
cmake/              build options and helper functions
scripts/check.sh    the complete check: formatting, builds, analysis, MISRA, coverage and the test run
third_party/        pinned Git submodules, never modified
```

[`docs/architecture.md`](docs/architecture.md) gives module responsibilities, the allowed
dependencies and where new code goes.

## Build and test

Requirements: CMake 3.25 or later, Ninja, GCC and Clang, each with its C++ compiler (`g++`,
`clang++`) for the NVS component of ESP-IDF. Clone with `--recurse-submodules`, then check out the
ESP-IDF sources, which the recursive clone skips:

```sh
bash scripts/fetch-esp-idf.sh
```

```sh
cmake --preset gcc
cmake --build --preset gcc
ctest --preset gcc
```

Presets: `gcc`, `clang`, `gcc-optimized` (gcc at `-O2` with assertions kept, for long campaigns),
`gcc-sanitizers`, `clang-sanitizers` (AddressSanitizer and UndefinedBehaviorSanitizer) and
`coverage` (gcov coverage, with the sanitizers on). Each builds into `build/<preset>/`.

## Checks

```sh
scripts/check.sh                 # every step
scripts/check.sh format build    # selected steps
```

| Step | Passes when |
|---|---|
| `format` | `clang-format` reports no change in any project C file |
| `build` | all four build presets build without warnings |
| `tidy` | `clang-tidy` reports nothing for production sources |
| `cppcheck` | `cppcheck` reports nothing for production sources |
| `misra` | the MISRA C:2012 addon of `cppcheck` reports nothing for the engine beyond the deviations in [misra-deviations.md](docs/misra-deviations.md) |
| `coverage` | every test passes in one run with the sanitizers on; `choice`, `explore`, `flashsim`, `jsonl`, `oracle`, `refmodel`, `shrink` and `engine` each keep at least 90% line coverage; `engine` keeps at least 80% branch coverage |
| `qemu` | the store-and-recover and shared-store-tasks programs on FreeRTOS pass on the ARM MPS2 AN385 board of QEMU |
| `renode` | the store-and-recover and shared-store-tasks programs on FreeRTOS pass on the STM32F407 board of Renode 1.17.0, through its model of the STM32F4 flash interface ([run-freertos-store.sh](emulation/renode/run-freertos-store.sh)), and the sample application records its cycles across random power cuts with a start-up check at each start ([run-sample-iot-power-cuts.sh](emulation/renode/run-sample-iot-power-cuts.sh)) |
| `zephyr` | the tests of the flash area port and the store-and-recover program pass on Zephyr's `native_sim` board ([run-native-sim.sh](platforms/zephyr/run-native-sim.sh)), and `clang-tidy` and `cppcheck` report nothing in the Zephyr sources |
| `powercut` | three seeded power cuts of the workload on QEMU each recover the state of the last acknowledged operation or of the one in progress ([run-power-cut.sh](emulation/qemu/run-power-cut.sh)) |

Additional tools: clang-format, clang-tidy, cppcheck, gcovr, Renode 1.17.0 (`renode` on the
`PATH`, or its path in `RENODE`), and for the `zephyr` step `dtc` and the Python packages listed in
[third-party.md](docs/third-party.md#zephyr).

Two scripts run outside `check.sh`:

```sh
scripts/memcheck.sh                           # every test of the gcc preset under valgrind memcheck
scripts/soak.sh <output directory> <first seed> <seed count> [jobs]
```

`memcheck.sh` fails when valgrind reports an error for any test, and needs valgrind. `soak.sh` runs the
scan campaigns of every library over the seeds `<first seed>` to `<first seed> + <seed count> - 1`, with
the option words of [scan-campaign.md](docs/scan-campaign.md) in each combination, and keeps the records
that violate a rule in `<output directory>/failing-cases.jsonl`; it writes nothing into the repository.
It runs at most `[jobs]` campaigns at once, by default as many as there are cores, and its outputs do not
depend on the number of jobs.

## Formal model

[`formal/anchor_commit.tla`](formal/anchor_commit.tla) models the anchor protocol of the flashkv engine
(format `v2`): each flash step, each power cut and each open, with the candidate rules as constants.
TLC checks four invariants: no open needs the full scan, two opens agree, the newest acknowledged write
is recovered, and no sequence number is held twice. TLC is run from `tla2tools.jar` (TLA+ tools 1.7.4,
MIT licence, see [third-party.md](docs/third-party.md)) on a Java runtime; the runs of this project used
Java 21.

```sh
TLA2TOOLS_JAR=/path/to/tla2tools.jar formal/run-model-check.sh build/formal/recommended \
    D=5 L=1 A=3 MaxWrites=6 SkipSlot=TRUE ReadBackClear=TRUE TornWalk=TRUE GuardSwitch=TRUE \
    AckNeedsAnchor=TRUE CapSpan=TRUE CapWalk=TRUE
```

The script writes `<stem>.cfg` with the constants given, `<stem>.log` with the TLC output, and prints one
summary line. Its exit code is TLC's: 0 when every invariant holds, 12 when one is violated.
`JAVA` names the java executable (default `java`) and `TLC_WORKERS` the worker threads (default 2).
[`formal/anchor_commit.cfg`](formal/anchor_commit.cfg) holds the recommended constants.

## Documents

| Document | Content |
|---|---|
| [architecture.md](docs/architecture.md) | Modules, dependencies, directory and naming conventions |
| [porting-guide.md](docs/porting-guide.md) | Running the engine on a new board: the flash port contract, the geometry rules, the FreeRTOS board layer and the two boards of the repository |
| [disk-format.md](docs/disk-format.md) | flashkv disk format v2: sector header, record, transaction, write and recovery protocol |
| [commit-and-recovery-protocol.md](docs/commit-and-recovery-protocol.md) | flashkv guarantees, why each holds, the tests that check them, and the worst-case cost of each call |
| [misra-deviations.md](docs/misra-deviations.md) | The engine's MISRA C:2012 deviations and their reasons |
| [flash-interface.md](docs/flash-interface.md) | Simulator API, timing, faults, trace replay and library flash contracts |
| [fault-model.md](docs/fault-model.md) | Fault models and their sources |
| [flash-image-format.md](docs/flash-image-format.md) | Flash image file format |
| [record-schema.md](docs/record-schema.md) | JSON Lines trace and scan record schema |
| [library-footprint.md](docs/library-footprint.md) | Static footprint of the seven comparison libraries: ROM, RAM and stack fields, the shims, and what is not counted |
| [oracle-rules.md](docs/oracle-rules.md) | Durability rules |
| [littlefs-adapter.md](docs/littlefs-adapter.md) | LittleFS adapter |
| [flashdb-adapter.md](docs/flashdb-adapter.md) | FlashDB adapter |
| [easyflash-adapter.md](docs/easyflash-adapter.md) | EasyFlash adapter |
| [spiffs-adapter.md](docs/spiffs-adapter.md) | SPIFFS adapter |
| [flashkv-adapter.md](docs/flashkv-adapter.md) | flashkv engine adapter and scan target |
| [levelx-adapter.md](docs/levelx-adapter.md) | LevelX NOR adapter, its flash driver, type header and scan target |
| [zephyr-nvs-adapter.md](docs/zephyr-nvs-adapter.md) | Zephyr NVS adapter, its flash driver and compatibility headers |
| [zephyr-settings-adapter.md](docs/zephyr-settings-adapter.md) | Zephyr settings adapter over its FCB backend, its flash driver, compatibility headers and scan target |
| [zms-adapter.md](docs/zms-adapter.md) | Zephyr ZMS adapter, its flash driver, compatibility headers and scan target |
| [scan-campaign.md](docs/scan-campaign.md) | Running a scan campaign for a target, replaying and tracing one case, replaying a trace, shortening a choice sequence, and sampling cuts on a multi-key workload |
| [third-party.md](docs/third-party.md) | Third-party components, versions and licenses |
