# EasyFlash adapter

The EasyFlash adapter runs the EasyFlash environment store on flashsim and exposes it through the
`kvapi` contract. The library is the submodule `third_party/easyflash` at commit `45d22e2` (MIT
licence, see [third-party.md](third-party.md)). The adapter's sources are in `adapters/easyflash/`.
The library's sources are compiled by the `easyflash_vendor` target in `cmake/third-party.cmake`.

## Build and configuration

- The vendor's sources compiled are `easyflash/src/easyflash.c`, `easyflash/src/ef_env.c` and
  `easyflash/src/ef_utils.c`. The vendor's port file `easyflash/port/ef_port.c` is not compiled:
  the adapter provides the port functions in `src/easyflash_kv.c`.
- `adapters/easyflash/config/ef_cfg.h` replaces the vendor's template `ef_cfg.h`. The vendor
  includes `<ef_cfg.h>` with angle brackets, and the configuration directory comes first on its
  include path.
- The geometry is fixed by the configuration: 16 erase sectors of 4096 bytes. The environment spans
  the whole device from address 0. The library erases one sector at a time (`EF_ERASE_MIN_SIZE`)
  and programs one byte at a time (`EF_WRITE_GRAN` is 8 bits).
- The adapter takes a device of exactly that geometry, with a read unit and a program unit of one
  byte. Any other geometry is refused with `INVALID_ARGUMENT`.
- The library writes its headers as host-order words, so the build refuses a big-endian host.

## Library state and boots

The library keeps all its mutable state in `.bss`: the environment and sector caches, the
initialisation flags, and the garbage-collection, recovery and complete-delete flags.

- The build links the library's objects into one relocatable object, `easyflash_state.o`, and renames
  its `.bss` section to `easyflash_state`. The linker then defines the section's bounds
  `__start_easyflash_state` and `__stop_easyflash_state`, which the adapter declares with a
  `NOLINTNEXTLINE` for the reserved-identifier checks.
- Every start zeroes that section with a volatile byte loop, then starts the library on the bound
  device. A start is a boot: the library's RAM is back at its load state, and a blank device is
  formatted. `easyflash_kv_create` and `reopen` are both starts.
- `scripts/check-easyflash-state.sh` checks that no named symbol of the library archive is in
  `.data`. The test `easyflash.state_sections` runs it, so a mutable variable that the library adds
  with an initial value fails the build instead of escaping the reset. The sanitizers' anonymous
  labels (names starting with a dot) and the coverage counters (names starting with `__gcov`) are
  instrumentation, not library state, and are allowed in `.data`.

## One live adapter

The library's port callbacks take no context pointer, so they reach the flash through one static
binding to the live adapter (`easyflash_bound_adapter`). The rules that follow from it:

- `easyflash_kv_create` returns `BUSY` while another adapter is alive.
- After `easyflash_kv_destroy`, a new create starts fresh on any device of the geometry.
- `reopen` accepts only the bound adapter's context; any other context is refused with
  `INVALID_ARGUMENT`.

## Keys and values

- A key is one to 16 bytes. The adapter stores it as a hexadecimal environment name of two digits
  per byte, so a name has at most 32 characters, and `EF_ENV_NAME_MAX` is 33 with the terminator.
- A value is at least one byte. A zero-length value is refused with `INVALID_ARGUMENT`.
- Each put replaces the value of its key. A remove deletes the key.
- Blank flash is formatted by the start of the library. The library then writes one default
  variable, named `ef-default`, with the value `0`. Its name has a hyphen, which no hexadecimal
  name has, so no key of the adapter names it.

## Operations

| Callback | Library call | Behaviour |
|---|---|---|
| `put` | `ef_set_env_blob` | Writes the value; `NO_SPACE` when the library reports a full environment |
| `get` | `ef_get_env_blob` | Reads the length first. A value that does not fit returns `BUFFER_TOO_SMALL` and leaves the caller's buffer and length unchanged |
| `remove` | `ef_del_env` | Deletes the key; `NOT_FOUND` when the key is absent |
| `sync` | `ef_save_env` | Performs no flash operation: the library writes each change when the change is made, and its save call does nothing in this mode |
| `reopen` | `easyflash_init` after the reset | Starts the library again on the same device, as a reboot does; the stored values stay |

The port functions map the library's flash calls to flashsim: `ef_port_read` to `fsim_read`,
`ef_port_write` to `fsim_program` and `ef_port_erase` to `fsim_erase_sector`. Each checks the
address range, and an erase checks that its start and size are whole sectors. The port's lock and
log functions do nothing.

A read that the range check or the device refuses returns `EF_READ_ERR` and fills the caller's
buffer with zeros. The library does not check the status of its port reads, and it parses the buffer
whatever the status is, so a refused read gives the library zeros and not the bytes that the buffer
held before. Without the fill the library reads the bytes of the stack, and those bytes depend on the
build's stack layout. The test `tests/adapters/easyflash/test_easyflash_refused_read.c` pins the fill
for a read refused by a power cut, for a read after the power loss, and for a read beyond the device.

## Sanitizers

The library's objects are built with the sanitizers of the build, except for three parts, which are
turned off for the `easyflash_vendor_raw` target in `cmake/third-party.cmake` when the sanitizers are
on. Two are parts of AddressSanitizer and one is a part of UndefinedBehaviorSanitizer:

- Global instrumentation (`--param asan-globals=0` for GCC, `-mllvm -asan-globals=0` for Clang). It
  moves the library's zero-initialised state from `.bss` to `.data`, out of the reach of the reset.
- Use-after-scope checking (`-fno-sanitize-address-use-after-scope`). The library reads a
  block-scoped object after its lifetime, described below; the first delete by key would be reported
  and the run would stop there.

- Shift-base checking of UndefinedBehaviorSanitizer (`-fno-sanitize=shift-base`). The library
  shifts a byte value by 24 places into a result that cannot be represented in `int`, described below.

Stack and heap checks of AddressSanitizer, and every other check of UndefinedBehaviorSanitizer, stay
on for the library. The three exceptions are for the library's objects only; the adapter's own
objects and the tests keep every check.

## Upstream defects

These are defects of the library as pinned at `45d22e2`. The submodule is not modified; the
defects are recorded here, outside the medium models, as memory-safety and undefined-behaviour
findings of the library.

- Use after the lifetime of a block-scoped object, in `del_env` (`ef_env.c`). The function declares
  `struct env_node_obj env;` at line 1082, inside `if (!old_env) {` (line 1081), and takes its address
  at line 1085 (`old_env = &env;`). The block ends at line 1090, and line 1096 reads
  `old_env->addr.start` after it. The path is taken by every delete by key, that is by every
  `ef_del_env` call, which the adapter's `remove` makes.
- Port reads whose status is not checked. The library calls `ef_port_read` at twelve places and
  checks the result at none: `ef_env.c` lines 297, 405, 436, 470, 530, 559, 570, 589, 788, 915, 1170
  and 1603. After a refused read, the library parses the buffer of the read. Stack bytes that a
  refused read leaves in the buffer decide the result of a call after a cut, so the adapter fills the
  buffer with zeros (see the port functions above).
- Left shift whose result cannot be represented in `int`, at `ef_env.c:473`, column 83
  (`(buf[i + 3] << 24)`). UndefinedBehaviorSanitizer reports 255 shifted by 24 places. Its
  shift-base check is off for the library's objects, so the runs do not print the report.

## Scan target

`easyflash_scan_target` (`src/scan_target.c`, declared in `include/easyflash_kv/scan_target.h`) runs
the store for `scan`. It takes the one layout of `easyflash_kv_supports_geometry` and sets
`static_binding`, because the adapter holds one live instance per process. It has no `suspend` and no
`resume`: the binding is held until the instance is destroyed.

The start of `create` formats a blank device, so a fresh target is formatted when it is created.
`format_and_mount` does not format: like `mount`, it restarts the library on the bound device, which
the store's `reopen` does, and it leaves the image as it is. The scan calls `format_and_mount` once per
case, right after `create`, on the image that `create` has just formatted
(`scan_case_mount_empty` in `harness/scan/src/case.c`).

The library's start reports no flash error: `ef_load_env` returns `EF_NO_ERR` whatever its walks find
(`ef_env.c:1746`), and the result of the default format is dropped (`ef_env.c:1759`). A clean cut that
stops a start on a blank or on a formatted image makes `mount` and `format_and_mount` return `OK`, with
the device interrupted, and the scan's recovery reads that interruption from the device. So the
`DEVICE_ERROR` of `mount` and `format_and_mount` is reached by no cut.

The store is the adapter's store, so its keys are the hexadecimal names of the adapter.

## Tests

`tests/adapters/easyflash/test_easyflash_scan.c` has the tests of the scan target. They cover its name;
the single layout it takes, with the refusal of each field that differs from it and of a NULL geometry;
its static binding and the absent `suspend` and `resume`; a format, put and get round trip through the
target; the refusal of a second instance while the first is alive, and the state after that refusal; the
`DEVICE_ERROR` of `create` for a refused geometry, and the free binding after it; the start stopped by a
clean cut, on a blank and on a formatted image; the image and the value that `format_and_mount` keeps; and
a value that survives a remount over the same device.

`tests/adapters/easyflash/test_easyflash_preload.c` has the preload of the scan campaign on the one
layout: the erase plan and the collection plan both fall at 1167 filler puts, and the uncut update
after 1166 filler puts erases nothing. Each record of the workload takes 52 bytes, and the update's
put is the last record slot of the fifteen sectors in use at 1167 filler puts. That put marks the
sector full, and the library collects the fifteen sectors, each holding obsolete filler records.

`tests/adapters/easyflash/test_easyflash_kv.c` has 17 tests. They run in one process as one ordinary
CTest entry, `easyflash.kv`, and the state check is the separate entry `easyflash.state_sections`.
They cover:

- the binding: a second create returns `BUSY` while the first adapter is alive, and a create after
  destroy starts fresh;
- the geometry refusal: an 8-sector device is refused with `INVALID_ARGUMENT`;
- formatting of a blank device: an absent key reads as `NOT_FOUND`;
- the round trip of literal bytes, and the replacement of a value;
- the refusal of an empty value, and the 16-byte and 17-byte key boundary;
- the buffer-too-small status and the unchanged output;
- the removal of an absent and of a present key;
- the sync that keeps every key, and the refusal of a NULL context;
- keys that differ only in the high nibble of one byte, which the encoding must keep apart;
- three seeded workloads (seeds `0x1001`, `0x2002` and `0x3003`) of 4000 operations on 24 keys. Each
  matches the reference model after every operation, and each reaches a get and a delete of an
  absent key and at least one sector erase;
- the reopen: the stored value reads back after a reopen;
- the cut: an overwrite is cut before its last program, the DELETED status of the old record. The
  overwrite's programs are at device operations 204 and 206 to 212, where the operation index counts
  every read, program and erase; the cut before operation 212 performs seven of the eight programs.
  The old record is left in PRE_DELETE with a valid CRC. The start after the remount recovers it with
  one program, the DELETED status of the old record at address 62, and the test asserts that count and
  address. Without the reset the start does not recover, and the test fails at that count.

The tests check exact literal values, and the seeded runs check the classes they reach. Not yet
covered: the `NO_SPACE` status.
