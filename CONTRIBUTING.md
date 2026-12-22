# Contributing

Bug reports, new adapters, chip profiles and fixes are welcome. For a larger change, open an issue first, so
that the design is agreed before the work starts.

## Reporting a power-cut failure

Give the command, the seed and the record line of the failing case from the JSON Lines file. The record holds
the cut and the recorded choices, so it is enough to replay the case. `shrink_choices` shortens the choices
first; [scan-campaign.md](docs/scan-campaign.md) shows how.

## Checks

```sh
scripts/check.sh quick    # format, clang-tidy, cppcheck and the assertion rule on the changed files
scripts/check.sh          # every step, including the test run under the sanitizers
scripts/check.sh format build    # selected steps
```

The comment at the top of [`scripts/check.sh`](scripts/check.sh) describes every step. The steps need these
tools beside those of the build:

| Tool | Steps |
|---|---|
| clang-format, clang-tidy, cppcheck, gcovr | `format`, `tidy`, `cppcheck`, `misra`, `coverage` |
| `arm-none-eabi-gcc` with newlib | `footprint`, `library_footprint`, `qemu`, `renode`, `powercut` |
| `qemu-system-arm`, the GLib headers, `pkg-config` | `qemu`, `powercut`, `tidy`, `cppcheck` |
| Renode 1.17.0, on the `PATH` or named by `RENODE` | `renode` |
| GNU make, `dtc` and the Python packages of [third-party.md](docs/third-party.md#zephyr) | `zephyr` |
| The Espressif QEMU fork and its Xtensa toolchain | `espressif_qemu` |
| The submodules `third_party/zephyr-at-*` | `zephyr_prefix_trees` |

CI runs every step except `espressif_qemu` and `zephyr_prefix_trees`; [porting-guide.md](docs/porting-guide.md)
gives the reason. The tool versions of CI are those of Debian 13. Three scripts run outside `check.sh`:
`scripts/memcheck.sh` (valgrind), `scripts/soak.sh` (scans over a range of seeds) and `scripts/fuzz.sh`
(corrupted flash images). The TLA+ model is checked with `formal/run-model-check.sh`.

## Code

- C11, without warnings under GCC and Clang. `.clang-format` decides the layout.
- The engine uses no dynamic memory, no variable-length arrays and no recursion, and it reaches flash only through
  `flash_port.h`.
- Every function that can fail returns a status, and every status is checked. Input from outside, including every
  byte read from flash, is validated.
- After the engine has validated a record, it works on the copy in RAM and does not read the record again.
- Data in flash is written and read through explicit little-endian functions, never by copying a structure.
- A comment states what the code does or guarantees. Public functions document their parameters, results and
  preconditions in the header.
- Files under `third_party/` are never modified. Compatibility code belongs in the adapter.

[architecture.md](docs/architecture.md) gives the module boundaries and the naming patterns.

## Tests

- A change of behaviour comes with a test that fails without it.
- A public function is tested on its main path, at its boundaries and for each status that it documents.
- A test asserts one exact outcome. The simulator is deterministic, so a test neither accepts two results nor a
  range where the inputs fix the value.
- A bug that a power cut exposes gets a regression test under `tests/regressions/`, which replays the recorded
  choices.
- A behaviour of the fault model needs a source in [fault-model.md](docs/fault-model.md).

## Commits and licensing

Keep one purpose in each commit, and write the subject in the imperative mood: "Add the ZMS scan target".
Contributions are accepted under the [MIT License](LICENSE).
