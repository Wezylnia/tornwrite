# tornwrite

[![CI](https://github.com/Wezylnia/tornwrite/actions/workflows/ci.yml/badge.svg)](https://github.com/Wezylnia/tornwrite/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

Power-loss testing for embedded flash storage, and a key-value store that passes it.

A device can lose power in the middle of a flash write. The interrupted program or erase leaves bits
that are old, new, or unstable, so that two reads of the same byte differ. tornwrite reproduces those
states on the host and checks what a storage library recovers from them. The repository has two parts:

- **The harness** simulates NOR flash, cuts the power at every flash operation of an update, reopens the
  store and compares it with a reference model. Every random decision goes through one interface and is
  recorded, so each failing case is replayed exactly and shortened to a few choices.
- **`flashkv`** is a small key-value store for NOR flash, in C11. An acknowledged write survives any later
  power cut, a transaction is applied in full or not at all, and the flash work of each call has an upper
  bound that the engine computes from the geometry. It allocates no memory and does not recurse.

Ten stores run in the same harness: LittleFS, FlashDB, SPIFFS, Zephyr NVS, ZMS and settings, ESP-IDF NVS,
EasyFlash, LevelX and `flashkv`.

## Quick start

Requirements: Linux or WSL, CMake 3.25 or later, Ninja, Python 3, and GCC or Clang with its C++ compiler
(one third-party library, ESP-IDF NVS, is written in C++).

```sh
git clone --recurse-submodules https://github.com/Wezylnia/tornwrite.git
cd tornwrite
bash scripts/fetch-esp-idf.sh     # a sparse checkout of the few ESP-IDF files that the build reads
cmake --preset gcc
cmake --build --preset gcc
ctest --preset gcc
```

The clone holds the Zephyr sources, about 490 MB when checked out. The submodules named `zephyr-at-<commit>`
are older Zephyr versions for a few regression tests; the clone skips them, and the build does not need them.

Cut the power at every flash operation of one LittleFS update:

```console
$ build/gcc/tools/run_scan littlefs 8x256-prog16 scan.jsonl 0x20261018
records=382 violations=0 skipped=0
clean_cut=376 torn_program=3 torn_erase=1 weak_sector=1 nested_recovery=1 operations_per_update=188
```

`scan.jsonl` has one line for each case, with the cut, the fault, the recorded choices and the rule that the
store broke, if any. [scan-campaign.md](docs/scan-campaign.md) describes the options, and shows how to replay,
trace and shorten one case.

## Using flashkv in firmware

The engine is in [`engine/`](engine) and depends on nothing but a C11 compiler. Compile `engine/src/*.c` with
`engine/include` on the include path, and fill a `struct fkv_flash_port` with the read, program and erase
functions of your flash:

```c
#include <flashkv/flashkv.h>

static struct fkv_store store; /* all memory of the store; the engine never allocates */

enum fkv_status count_boot(const struct fkv_flash_port *port, uint32_t *boots)
{
    static const uint8_t key[] = "boots";
    uint8_t value[4] = {0};
    size_t length = 0;

    enum fkv_status status = fkv_open(&store, port); /* erased flash opens as an empty store */
    if (status != FKV_OK) {
        return status;
    }
    status = fkv_get(&store, key, sizeof(key) - 1U, value, sizeof(value), &length);
    if (status != FKV_OK && status != FKV_NOT_FOUND) {
        return status;
    }
    *boots = ((uint32_t)value[0] | (uint32_t)value[1] << 8U | (uint32_t)value[2] << 16U |
              (uint32_t)value[3] << 24U) + 1U;
    for (size_t i = 0; i < sizeof(value); i++) {
        value[i] = (uint8_t)(*boots >> (8U * i));
    }
    /* Once fkv_put returns FKV_OK, the value survives a power cut. */
    return fkv_put(&store, key, sizeof(key) - 1U, value, sizeof(value));
}
```

- The capacities are compile-time constants in [`config.h`](engine/include/flashkv/config.h). The defaults are
  32 keys, keys of up to 16 bytes, values of up to 64 bytes and 8 operations in a transaction.
- With the defaults the engine takes 11,808 bytes of ROM and 5,356 bytes of RAM on a Cortex-M3, stack included
  (`scripts/engine-footprint.sh`).
- Transactions, iterators, snapshots, readers in other tasks and a time series are in
  [`flashkv.h`](engine/include/flashkv/flashkv.h) and [`series.h`](engine/include/flashkv/series.h).
- [porting-guide.md](docs/porting-guide.md) states what the engine expects of the flash port.
  [`platforms/`](platforms) has ports for FreeRTOS and Zephyr.

## Testing another storage library

A library joins the harness through one adapter, which binds it to the simulated flash and to the common
key-value interface [`kvapi`](harness/kvapi), and one scan target. The scanner and the rules then run on it
unchanged. [architecture.md](docs/architecture.md) states where the files go;
[`adapters/littlefs`](adapters/littlefs) is a compact example.

## What is modelled, and what is not

- The faults are clean cuts, torn programs, torn erases, weak sectors, unstable reads and cuts during recovery.
  [fault-model.md](docs/fault-model.md) names the source of each: a measurement, a datasheet or a vendor note.
- The model is derived from those sources. It has not been calibrated on a physical chip.
- `flashkv` runs in the simulator and on emulated boards: QEMU (Cortex-M3 and ESP32), Renode (STM32F407) and
  Zephyr's `native_sim`. It has not been run on a physical board.
- A violation shows a state that the model allows. [`tests/regressions`](tests/regressions) keeps the recorded
  choices of the cases that were traced to their cause in the code of a library.

## Repository layout

| Directory | Content |
|---|---|
| [`engine/`](engine) | The `flashkv` storage engine, with no dependency on the other modules |
| [`harness/`](harness) | The flash simulator, the choice drivers, the reference model, the rules, the scanner and the explorer |
| [`adapters/`](adapters) | One directory for each storage library |
| [`tools/`](tools) | Command-line programs: scans, explorations, comparisons, replays and the shortening of a case |
| [`platforms/`](platforms), [`emulation/`](emulation) | The FreeRTOS and Zephyr ports, and the scripts that run them on emulated boards |
| [`demo/`](demo) | A sample IoT application and a demonstration of unstable bits |
| [`analysis/`](analysis) | Python scripts that turn the records into tables and charts |
| [`formal/`](formal) | A TLA+ model of the engine's anchor protocol |
| [`tests/`](tests) | Unit tests, bounded scans, regressions, fuzz targets and CBMC proofs |
| [`third_party/`](third_party) | Pinned submodules, never modified |

## Documentation

| Topic | Documents |
|---|---|
| Structure | [architecture.md](docs/architecture.md) |
| The engine | [disk-format.md](docs/disk-format.md), [commit-and-recovery-protocol.md](docs/commit-and-recovery-protocol.md), [porting-guide.md](docs/porting-guide.md), [misra-deviations.md](docs/misra-deviations.md) |
| The simulator | [fault-model.md](docs/fault-model.md), [flash-interface.md](docs/flash-interface.md), [flash-image-format.md](docs/flash-image-format.md) |
| Running tests on a library | [scan-campaign.md](docs/scan-campaign.md), [exploration.md](docs/exploration.md), [oracle-rules.md](docs/oracle-rules.md), [record-schema.md](docs/record-schema.md) |
| Comparing libraries | [comparison.md](docs/comparison.md), [library-footprint.md](docs/library-footprint.md) |
| Adapters | [littlefs](docs/littlefs-adapter.md), [flashdb](docs/flashdb-adapter.md), [spiffs](docs/spiffs-adapter.md), [zephyr nvs](docs/zephyr-nvs-adapter.md), [zms](docs/zms-adapter.md), [zephyr settings](docs/zephyr-settings-adapter.md), [esp-idf nvs](docs/esp-idf-nvs-adapter.md), [easyflash](docs/easyflash-adapter.md), [levelx](docs/levelx-adapter.md), [flashkv](docs/flashkv-adapter.md) |
| Demos | [sample-iot-demo.md](docs/sample-iot-demo.md), [unstable-bit-demo.md](docs/unstable-bit-demo.md) |
| Dependencies | [third-party.md](docs/third-party.md) |

## Contributing

[CONTRIBUTING.md](CONTRIBUTING.md) lists the checks that a change has to pass and the rules for code and tests.

## License

MIT, see [LICENSE](LICENSE). One file differs: the QEMU plugin
[`emulation/qemu/power-cut/cut-plugin.c`](emulation/qemu/power-cut/cut-plugin.c) is GPL-2.0-or-later, as the
QEMU header it is built against. It runs only on the host, in the power-cut campaign, and is not part of the
engine or the harness. The libraries under `third_party/` keep their own licenses, listed in
[third-party.md](docs/third-party.md).
