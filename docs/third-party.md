# Third-Party Components

## Build flags of the vendor targets

Every vendor target that compiles a source under `third_party/` is built with `-ftrivial-auto-var-init=zero`,
for its C sources and its C++ sources. The code of a vendor then never reads an automatic variable that it has
not written, so its records do not depend on the stack contents of the host. The flag is set by
`tornwrite_vendor_compile_flags` in `cmake/third-party.cmake`, which applies it to the vendor targets of that
file, and by the same call for `esp_idf_nvs_vendor` (`adapters/esp_idf_nvs/CMakeLists.txt`) and for
`flashdb_file_mode_vendor` (`tests/CMakeLists.txt`). The vendor sources are not modified.

The CTest test `third_party.compile_flags` (`tests/scripts/test_third_party_compile_flags.py`) reads
`compile_commands.json` of the build and fails when a compile command of a `third_party/` source lacks the flag.

## Unity

- Repository: [ThrowTheSwitch/Unity](https://github.com/ThrowTheSwitch/Unity)
- Release: `v2.7.0`
- Pinned commit: `b6763fbd9cedfacaa89e2ad9fd00d615a234e355`
- License: MIT, as stated in `third_party/unity/LICENSE.txt`
- Location: `third_party/unity` Git submodule
- Local modifications: none

## littlefs

- Repository: [littlefs-project/littlefs](https://github.com/littlefs-project/littlefs)
- Release: `v2.11.3`
- Pinned commit: `6cb4e86540eca0d9ba62500a298385c9d863c8be`
- License: BSD 3-Clause, as stated in `third_party/littlefs/LICENSE.md`
- Location: `third_party/littlefs` Git submodule
- Local modifications: none

## FlashDB

- Repository: [armink/FlashDB](https://github.com/armink/FlashDB)
- Release: `2.2.0`
- Pinned commit: `65a87640bf816effc84ca161f5254878677232b8` (tag `2.2.0`)
- License: Apache License 2.0, as stated in `third_party/flashdb/LICENSE`
- Location: `third_party/flashdb` Git submodule
- Local modifications: none
- Use: KVDB adapter in FAL mode. The adapter does not use the file mode; only the target
  `flashdb_file_mode_vendor` compiles it, for the test `regressions.flashdb.file_mode_default_cut`.
- Compile flag: `-Wno-format` on the `flashdb_vendor` target; FAL prints a `size_t` with a signed field width in its partition loader.

## EasyFlash

- Repository: [armink/EasyFlash](https://github.com/armink/EasyFlash)
- Pinned commit: `45d22e238adbabb4a070835fcf0c05673b35ec71` (default branch, 2026-11-13), the submodule `third_party/easyflash`
- License: MIT License, Copyright (c) 2014-2020 Armink, in `LICENSE` at that commit. A Gitee mirror of the library states GPL-3.0; the upstream file governs.
- Local modifications: none
- Use: the environment store of `adapters/easyflash` ([easyflash-adapter.md](easyflash-adapter.md)). The
  library's `easyflash.c`, `ef_env.c` and `ef_utils.c` are compiled; the adapter provides the port
  functions and the configuration header, and the library's port file is not compiled.
- Compile flags: under Clang, `-Wno-tautological-constant-out-of-range-compare`; the sanitizer builds
  turn off three checks for the library's objects ([Sanitizers](easyflash-adapter.md#sanitizers)).

## LevelX

- Repository: [eclipse-threadx/levelx](https://github.com/eclipse-threadx/levelx)
- Release: `v6.5.2.202603_rel`
- Pinned commit: `d00483d4d457550704fe136595ea133715c93f9f` (tag `v6.5.2.202603_rel`)
- License: MIT License, Copyright (c) 2024 - present Microsoft Corporation, in `LICENSE.txt` at that commit; the README names this file as the licence
- Location: `third_party/levelx` Git submodule
- Local modifications: none
- Use: the NOR flash manager (`common/src/lx_nor_flash_*.c`, without `lx_nor_flash_simulator.c`) in its standalone mode, compiled by the `levelx_vendor` target with `LX_STANDALONE_ENABLE`, `LX_NOR_ENABLE_CONTROL_BLOCK_FOR_DRIVER_INTERFACE` and `LX_NOR_DISABLE_EXTENDED_CACHE`. The ThreadX type names come from `adapters/levelx/config/levelx_types.h`, included before every file, with a 32-bit `ULONG`; the flash driver is `adapters/levelx/src/flash_driver.c`.
- Compile flag: `-fno-sanitize=shift-base` on the objects of `levelx_vendor` in the sanitizer builds; `lx_nor_flash_open_extended.c` shifts 1 left by 31 places for a block of 31 physical sectors.

## SPIFFS

- Repository: [pellepl/spiffs](https://github.com/pellepl/spiffs)
- Release: `0.3.7`
- Pinned commit: `287148c46587089c4543a21eef2d6e9e14b88364` (tag `0.3.7`)
- License: MIT, as stated in `third_party/spiffs/LICENSE`
- Location: `third_party/spiffs` Git submodule
- Local modifications: none
- Use: file system used as a key-value store (two slot files per key) in the SPIFFS adapter; the
  library's configuration is supplied by `adapters/spiffs/config/spiffs_config.h`.

## Zephyr

- Repository: [zephyrproject-rtos/zephyr](https://github.com/zephyrproject-rtos/zephyr)
- Release: `v4.4.2`
- Pinned commit: `dccb09599635bdff17633fa7e9dab014b91dce90` (tag `v4.4.2`)
- License: Apache License 2.0, as stated in `third_party/zephyr/LICENSE`
- Location: `third_party/zephyr` Git submodule, cloned shallow (`shallow = true` in `.gitmodules`),
  with the whole tree checked out (316 MB): the Zephyr module of `platforms/zephyr` builds with
  Zephyr's own build system, its `native_sim` board, `arch/posix`, the kernel and the flash simulator
  driver.
- Local modifications: none
- Use: the NVS key-value store (`subsys/kvss/nvs/nvs.c`) and the ZMS key-value store
  (`subsys/kvss/zms/zms.c`), each with the CRC8 routine that it checks its entries with
  (`subsys/crc/crc8_sw.c`). NVS is compiled by the `zephyr_nvs_vendor` target and ZMS by the
  `zms_vendor` target. The other Zephyr headers these sources include are replaced by the
  compatibility headers in `adapters/zephyr_nvs/compat` and `adapters/zms/compat`, and the flash
  drivers they call are in `adapters/zephyr_nvs/src/flash_device.c` and
  `adapters/zms/src/flash_device.c`. The build reads only these sources and
  `include/zephyr/kvss/nvs.h`, `include/zephyr/kvss/zms.h` and `include/zephyr/sys/crc.h`.
- Use by the settings adapter: the settings subsystem (`subsys/settings/src/settings.c`,
  `settings_store.c`, `settings_line.c` and `settings_fcb.c`), the flash circular buffer that stores its
  records (`subsys/fs/fcb/`: `fcb.c`, `fcb_append.c`, `fcb_elem_info.c`, `fcb_getnext.c`, `fcb_rotate.c`
  and `fcb_walk.c`) and the CRC8 routine of the FCB sector headers (`subsys/crc/crc8_sw.c`). They are
  compiled by the `zephyr_settings_vendor` target with `CONFIG_SETTINGS_FCB_NUM_AREAS=1` and
  `CONFIG_SETTINGS_FCB_MAGIC=0x5E7F3C0D`. The Zephyr headers they include are replaced by the
  compatibility headers in `adapters/zephyr_settings/compat`, and the flash areas they use are in
  `adapters/zephyr_settings/src/settings_flash.c`.
- Use by the Zephyr module: `platforms/zephyr/run-native-sim.sh` builds the applications of the
  module with Zephyr's CMake package (`share/zephyr-package`) for `native_sim/native/64`, with the
  host compiler. Without a west workspace the module is passed in `ZEPHYR_MODULES`, so west is not
  needed. The build needs `dtc` 1.7.2 (Debian `device-tree-compiler`) and the Python packages of
  Zephyr's `scripts/requirements-base.txt` that the build imports: `pyelftools` 0.32, `PyYAML` 6.0.2,
  `pykwalify` 1.8.0, `jsonschema` 4.19.2 and `packaging` 25.0, from Debian trixie.

## Zephyr trees of the parent commits

Each tree below is the parent commit of the upstream merge that fixes one Zephyr defect. Each is a
shallow Git submodule of the Zephyr repository, named by its commit. `.gitmodules` sets
`update = none` for each, so `git submodule update`, also with `--recursive`, leaves them alone; the
default build and `scripts/check.sh` do not fetch them. The licence of all six is Apache License 2.0.
The option `TORNWRITE_ZEPHYR_PREFIX_TREE` with `TORNWRITE_ZEPHYR_PREFIX_STORE`
(`cmake/third-party.cmake`) compiles one store from one of them into the target
`zephyr_prefix_store_vendor`; both options are empty by default. The NVS and the ZMS store of
`zephyr-at-f1c83bca` and the NVS and the ZMS store of `zephyr-at-c200ff1e`, and the NVS store of `zephyr-at-1c128d59`, compile from their own
files. The NVS store of `zephyr-at-004296ca`, of `zephyr-at-50ed105d` and of `zephyr-at-c387a0dd` predates `nvs_mount`: it names
its headers without the `zephyr/` prefix and attaches its device by name in `nvs_init`. Its headers come
from `adapters/zephyr_nvs/compat-unprefixed`, and `adapters/zephyr_nvs/src/prefix_tree_attach.c` answers
the name lookup. With the NVS option the adapter links the store of the named tree (the target
`zephyr_nvs_store_vendor`), in place of the pinned one. None of these three older trees has a ZMS store,
and the option refuses that store. The value `zephyr` names the pinned tree itself, so that a
regression built with the option runs on the pinned store as well.

The step `zephyr_prefix_trees` of `scripts/check.sh` builds the regression targets of the five trees that
have them, each with the option and the NVS store. It reads the trees from `TORNWRITE_ZEPHYR_TREE_ROOT`,
which defaults to `third_party/`; the environment variable `ZEPHYR_TREE_ROOT` sets that root for the step, so a
check tree can read the trees of the checked-out repository without copying them. The step is local only: see
[porting guide](porting-guide.md).

### zephyr-at-50ed105d

- Repository: [zephyrproject-rtos/zephyr](https://github.com/zephyrproject-rtos/zephyr)
- Commit: `50ed105d0537d2d299b4d0d29da6e02bc5afb1b6`, the parent of the merge `0171bd95` of
  [pull request 26408](https://github.com/zephyrproject-rtos/zephyr/pull/26408), which fixes
  [zephyr#26407](https://github.com/zephyrproject-rtos/zephyr/issues/26407) (NVS)
- License: Apache License 2.0, in `LICENSE` at the tree root and in the SPDX line of each file below
- Location: `third_party/zephyr-at-50ed105d`, Git submodule, `shallow = true`, `update = none`
- Files of the change, with the SHA-256 of each in this tree:
  - `subsys/fs/nvs/nvs.c`: `2627bbdf1b02f66f42e63b20c1b2cf3396506dea06f8afa3c0fd2b8fe34bf8a1`
  - `tests/subsys/fs/nvs/src/main.c`: `69b354cb0e05d170ee42815df72682edf1db3c782099bbda730016302af18c99`
- Local modifications: none
- Use: the Zephyr NVS store at this commit, with the change of pull request 26408 and without the change of pull request 34957. The store has no GC-done ATE, so the torn erase that ends a collection reproduces the mechanism of zephyr#34722

### zephyr-at-c387a0dd

- Repository: [zephyrproject-rtos/zephyr](https://github.com/zephyrproject-rtos/zephyr)
- Commit: `c387a0dd575de5e607faf77fe02cda845517559f`, the parent of the merge `5e9d6d63` of
  [pull request 34957](https://github.com/zephyrproject-rtos/zephyr/pull/34957), which fixes
  [zephyr#34722](https://github.com/zephyrproject-rtos/zephyr/issues/34722) (NVS)
- License: Apache License 2.0, in `LICENSE` at the tree root and in the SPDX line of each file below
- Location: `third_party/zephyr-at-c387a0dd`, Git submodule, `shallow = true`, `update = none`
- File of the change, with the SHA-256 in this tree:
  - `subsys/fs/nvs/nvs.c`: `152de4fddf540463722b9bff584b892ccdf2c5863839e61298d3f94eb4b22a8f`
- Local modifications: none
- Use: the Zephyr NVS store at this commit, without the change of pull request 34957

### zephyr-at-c200ff1e

- Repository: [zephyrproject-rtos/zephyr](https://github.com/zephyrproject-rtos/zephyr)
- Commit: `c200ff1eb4e30e06ae53e9cb9cb77515d1708509`, the parent of the merge `63bfb2d6` of
  [pull request 103028](https://github.com/zephyrproject-rtos/zephyr/pull/103028), which fixes
  [zephyr#103029](https://github.com/zephyrproject-rtos/zephyr/issues/103029) (NVS)
- License: Apache License 2.0, in `LICENSE` at the tree root and in the SPDX line of each file below
- Location: `third_party/zephyr-at-c200ff1e`, Git submodule, `shallow = true`, `update = none`
- Files of the change, with the SHA-256 of each in this tree:
  - `subsys/fs/nvs/nvs.c`: `cb217bdb279e31867a7c0a3139c95df82f34d4d4568b1ec726325a4065d248f1`
  - `tests/subsys/fs/nvs/src/main.c`: `e6f0038a87daa6006cb4aabe7ed07b9afb2dd67ae394f313f6e2c6535d3d4d3c`
- Local modifications: none
- Use: the Zephyr NVS store at this commit, without the change of pull request 103028

### zephyr-at-f1c83bca

- Repository: [zephyrproject-rtos/zephyr](https://github.com/zephyrproject-rtos/zephyr)
- Commit: `f1c83bca8f9d0c71082f29f390928cd1d856d32c`, the parent of the merge `2eba2e9c` of
  [pull request 87834](https://github.com/zephyrproject-rtos/zephyr/pull/87834), which fixes
  [zephyr#84874](https://github.com/zephyrproject-rtos/zephyr/issues/84874) (ZMS)
- License: Apache License 2.0, in `LICENSE` at the tree root and in the SPDX line of each file below
- Location: `third_party/zephyr-at-f1c83bca`, Git submodule, `shallow = true`, `update = none`
- File of the change, with the SHA-256 in this tree:
  - `subsys/fs/zms/zms.c`: `e8583f2608e4f6aa95c1149930b1c2a72c0d9c1b9d307aac33d539a13f89e543`
- Local modifications: none
- Use: the Zephyr ZMS store at this commit, without the change of pull request 87834

### zephyr-at-004296ca

- Repository: [zephyrproject-rtos/zephyr](https://github.com/zephyrproject-rtos/zephyr)
- Commit: `004296ca56c973c20533c33edf9963aa7984ceb5`, the parent of `50ed105d`, the code commit of
  [pull request 26408](https://github.com/zephyrproject-rtos/zephyr/pull/26408), which fixes
  [zephyr#26407](https://github.com/zephyrproject-rtos/zephyr/issues/26407) (NVS)
- License: Apache License 2.0, in `LICENSE` at the tree root (SHA-256
  `2e54cd84a645bea25943c75dd8ae67cb291e66a47a11578333c9b4b3b6b86c85`) and in the SPDX line of each file below
- Location: `third_party/zephyr-at-004296ca`, Git submodule, `shallow = true`, `update = none`
- Files of the change, with the SHA-256 of each in this tree:
  - `subsys/fs/nvs/nvs.c`: `dbedca1fccd180f7d319e2c925c49b7a71c9bb78dd7f21a14017432d6f75c3d3`
  - `tests/subsys/fs/nvs/src/main.c`: `ecc95bce6fc08a1aafc2e01d79f44693de67a1dfe3986fd9e270a3b7d02b5e54`
- Local modifications: none
- Use: the Zephyr NVS store at this commit, without the change of pull request 26408. Its headers are the
  ones of `fs/nvs.h`, and its device is attached by name, as at `zephyr-at-50ed105d`

### zephyr-at-1c128d59

- Repository: [zephyrproject-rtos/zephyr](https://github.com/zephyrproject-rtos/zephyr)
- Commit: `1c128d59b5e1561dafdc1c7b246b8eb1d9857a97`, the parent of `c200ff1e`, the code commit of
  [pull request 103028](https://github.com/zephyrproject-rtos/zephyr/pull/103028), which fixes
  [zephyr#103029](https://github.com/zephyrproject-rtos/zephyr/issues/103029) (NVS)
- License: Apache License 2.0, in `LICENSE` at the tree root (SHA-256
  `2e54cd84a645bea25943c75dd8ae67cb291e66a47a11578333c9b4b3b6b86c85`) and in the SPDX line of each file below
- Location: `third_party/zephyr-at-1c128d59`, Git submodule, `shallow = true`, `update = none`
- Files of the change, with the SHA-256 of each in this tree:
  - `subsys/fs/nvs/nvs.c`: `36430eb5f73955c55ab18a3770e791224d29208c168034a018f581f90d88bea7`
  - `tests/subsys/fs/nvs/src/main.c`: `5eef55e0a4a941c16049a4ffbf20eecedd5672a0d3a236d8900a6f7564f38d71`
- Local modifications: none
- Use: the Zephyr NVS store at this commit, without the change of pull request 103028. The tree already holds
  the changes of pull requests 26408 and 34957

## ESP-IDF

- Repository: [espressif/esp-idf](https://github.com/espressif/esp-idf)
- Release: `v5.5.6`
- Pinned commit: `880a203ae603d08a94d06aa01e0d6761958e5e9e` (tag `v5.5.6`, an annotated tag)
- License: Apache License 2.0, as stated in `third_party/esp-idf/LICENSE` and in the SPDX line of
  each checked-out source. `nvs_handle.hpp`, `nvs_partition_lookup.cpp` and
  `nvs_partition_lookup.hpp` carry no licence line and fall under the repository's `LICENSE`.
- Location: `third_party/esp-idf` Git submodule. Its update mode is `none` in `.gitmodules`, so
  `git submodule update`, also with `--recursive`, leaves it alone and never clones the nested
  submodules of ESP-IDF. `scripts/fetch-esp-idf.sh` checks it out at the pinned commit as a shallow
  clone (`--depth 1`) with the blob filter (`--filter=blob:none`) and a sparse checkout (non-cone) of
  these paths, about 1.3 MB:
  - `LICENSE`
  - `components/nvs_flash/`
  - `components/esp_common/include/esp_attr.h`, `esp_bit_defs.h`, `esp_compiler.h` and `esp_err.h`
  - `components/esp_partition/include/esp_partition.h`
  - `components/esp_rom/include/esp_rom_crc.h` and `components/esp_rom/linux/esp_rom_crc.c`
- Local modifications: none
- Use: the NVS key-value store of the `nvs_flash` component, compiled for the host by the
  `esp_idf_nvs_vendor` target of `adapters/esp_idf_nvs/CMakeLists.txt`: the component's C++ sources
  of its host build, except the bootloader reader `nvs_bootloader.c`, and the host CRC32 routine of
  `esp_rom` that checks its entries. The C++ sources are compiled with the standard of the ESP-IDF
  host build (`gnu++2b` where the compiler accepts it), without exceptions and RTTI, and with
  `ESP_PLATFORM` and `LINUX_TARGET` defined. The ESP-IDF headers that the sparse checkout leaves
  out are replaced by the compatibility headers in `adapters/esp_idf_nvs/compat`: `sdkconfig.h`
  (target Linux, every NVS option at its default), `esp_log.h`, `esp_heap_caps.h` and
  `spi_flash_mmap.h`.

### ESP-IDF sources of the FreeRTOS port

- Paths of the sparse checkout above that the ESP32 FreeRTOS port reads:
  - `components/freertos/FreeRTOS-Kernel/`, `components/freertos/config/`,
    `components/freertos/esp_additions/`, `components/freertos/port_common.c`, `port_systick.c` and
    `port_systick.h`
  - `components/xtensa/include/`, `components/xtensa/esp32/include/`, `components/xtensa/xtensa_context.S`,
    `xtensa_vectors.S`, `xtensa_intr.c`, `xtensa_intr_asm.S` and `xtensa_loadstore_handler.S`
  - `components/soc/esp32/include/soc/soc_caps.h`
  - `components/esp_system/include/esp_private/crosscore_int.h` and `esp_int_wdt.h`
  - `components/esp_common/include/esp_assert.h` and `esp_macros.h`
- Use: the FreeRTOS kernel with the Xtensa port of ESP-IDF, the context save and restore code, the
  exception vectors and the interrupt dispatch, built for the ESP32 with the Xtensa toolchain of the
  section above and run under the Espressif QEMU fork. The ESP-IDF headers that the sparse checkout
  leaves out are replaced by compatibility headers of the platform directory.
- Local modifications: none. The linker script, the start-up code and the platform functions are
  written for this project; they are not ESP-IDF files.

## FreeRTOS-Kernel

- Repository: [FreeRTOS/FreeRTOS-Kernel](https://github.com/FreeRTOS/FreeRTOS-Kernel)
- Release: `V11.3.2`
- Pinned commit: `8a59a4b19bf72977819feddef87d41163ced7004`
- License: MIT, as stated in `third_party/FreeRTOS-Kernel/LICENSE.md`
- Location: `third_party/FreeRTOS-Kernel` Git submodule; `platforms/freertos/build-program.sh`, which
  builds the programs of the QEMU and Renode runs, compiles its kernel files and the ARM_CM3 port with
  the heap_4 allocator
- Local modifications: none

## QEMU plugin header

- Repository: [QEMU](https://gitlab.com/qemu-project/qemu)
- Release: `10.0.13`, tag `v10.0.13`
- Pinned commit: not recorded. The release tarball carries no commit id, and the tag was not resolved
  against the upstream repository.
- Source: the release tarball `qemu-10.0.13.tar.xz`, 141,718,608 bytes, SHA-256
  `4a59b74dac7ead8b162a7c4595dcbbeebe989b90c89cfe6bb4dec5447342f6fa`. It was downloaded from the QEMU
  release server and is kept outside the repository.
- File in the source tree: `include/qemu/qemu-plugin.h`
- License: GPL-2.0-or-later, as stated in the file's SPDX line and licence notice. The release's
  `COPYING` file is the GNU General Public License, version 2.
- Copy: `third_party/qemu-headers/qemu-plugin.h`, unchanged
- SHA-256 of `qemu-plugin.h`: `ceca12f3ba448340b38223617b1c66d7b92e0e0d78687d1e108c42287542836e`
- Plugin API: `QEMU_PLUGIN_VERSION` 4. `qemu-system-arm` 10.0.13 loads the plugin built against this
  header; the power-cut campaign runs with it.
- Use: the header of the cut plugin `emulation/qemu/power-cut/cut-plugin.c`.
  `emulation/qemu/run-power-cut.sh` compares the SHA-256 of the copy with the value above before it
  builds the plugin.
- License of the cut plugin: its source is GPL-2.0-or-later, as the header it is built against. The rest
  of the repository is under the MIT License (`LICENSE`).
- Local modifications: none

## TLA+ tools

- Repository: [tlaplus/tlaplus](https://github.com/tlaplus/tlaplus)
- Release: `v1.7.4`, file `tla2tools.jar`, SHA-256 `936a262061c914694dfd669a543be24573c45d5aa0ff20a8b96b23d01e050e88`
- License: MIT, as stated in the `LICENSE` file of the repository
- Location: not in the repository. `formal/run-model-check.sh` reads the jar from `TLA2TOOLS_JAR`.
- Use: the TLC model checker for `formal/anchor_commit.tla`
- Local modifications: none

## Java runtime for TLC

- Build: Eclipse Temurin 21.0.13 portable JRE (`OpenJDK`), obtained from the Adoptium release server
- License: GPL-2.0 with the Classpath Exception, the licence of OpenJDK
- Location: not in the repository; `formal/run-model-check.sh` runs the executable named by `JAVA`
- Use: runs TLC only
- Local modifications: none

## Espressif QEMU fork

- Repository: [espressif/qemu](https://github.com/espressif/qemu), branch `esp-develop`
- Release: `esp_develop_9.2.2_20260417` (release tag `esp-develop-9.2.2-20260417`); `qemu-system-xtensa --version` reports `9.2.2 (esp_develop_9.2.2_20260417)`
- Source: release archive `qemu-xtensa-softmmu-esp_develop_9.2.2_20260417-x86_64-linux-gnu.tar.xz`, 15,619,396 bytes, SHA-256 `0eecb2a34a5586c0e59110f77b9343b7b336e82fdb0e1a30e1dc1bab8a547e35`, from `https://github.com/espressif/qemu/releases/download/esp-develop-9.2.2-20260417/`. The name, size and SHA-256 are those of the ESP-IDF v5.5.6 `tools/tools.json` manifest; the archive was checked with `sha256sum` before extraction.
- License: GPL-2.0, as stated in the fork's `README.rst` ("QEMU as a whole is released under the GNU General Public License, version 2"). The archive has no licence file.
- Location: not in the repository. The scripts take `qemu-system-xtensa` from the `PATH`.
- Use: runs the ESP32 programs of `emulation/espressif-qemu/`
- Local modifications: none

## Xtensa ESP32 toolchain

- Repository: [espressif/crosstool-NG](https://github.com/espressif/crosstool-NG)
- Release: `esp-14.2.0_20260121`; `xtensa-esp32-elf-gcc --version` reports GCC `14.2.0` (crosstool-NG `esp-14.2.0_20260121`)
- Source: release archive `xtensa-esp-elf-14.2.0_20260121-x86_64-linux-gnu.tar.xz`, 176,559,292 bytes, SHA-256 `da31f36d79d4e99f24e55a90a71e65d5694714f16199960bf7885724b706a48c`, from `https://github.com/espressif/crosstool-NG/releases/download/esp-14.2.0_20260121/`. The values are those of the ESP-IDF v5.5.6 `tools/tools.json` manifest; the archive was checked with `sha256sum` before extraction.
- License: each component keeps its licence text in the archive's `share/licenses/` directory (automake, binutils, crosstool-ng, gcc, gmp, isl, mpc, mpfr, newlib, picolibc, zlib, zstd).
- Location: not in the repository. The scripts take `xtensa-esp32-elf-gcc` from the `PATH`.
- Use: compiles and links the ESP32 programs of `emulation/espressif-qemu/`
- Local modifications: none
