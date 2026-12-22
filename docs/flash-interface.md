# Flash Interface

## Common simulator API

The simulator accepts byte offsets and byte lengths. Geometry uses a uniform sector size, a read unit, a program unit, and a sector count. The total device size is `sector_size_bytes * sector_count`; creation rejects multiplication overflow and invalid geometry. The generic NOR profile initializes and erases bytes to `0xFF` and applies `old AND requested` when programming. Geometry defines read and program alignment; set the corresponding unit to one for byte-granular operations.

The public API uses an opaque device handle. Creation returns a device through an output parameter; destruction releases the device and its owned host allocations. Read buffers are caller-owned. All status-returning functions return zero on success and a negative module error on failure. APIs check `length <= total_size - address` before forming an end address. Operations with invalid arguments leave device state unchanged.

The profile supplies its erased value and deterministic normal program and erase callbacks. The device copies the profile fields but retains its context pointer, so the context must remain valid until the device is destroyed. Geometry defines read and program alignment. The simulator does not branch on a profile name; interruption and unstable-read choices are delegated to `choice`. The library has two profiles, `fsim_profile_generic_nor` and `fsim_profile_pre_programming_nor`, whose torn erase can stop in a pre-program step, and four boards that use the generic NOR bit rules ([board profiles](#board-profiles-program-pages-and-end-of-life)).

## Timing and counters

The timing model charges nanoseconds per byte for reads and programs and nanoseconds per sector for erase. New devices start with zero rates. Changing the rates affects future operations and leaves accumulated statistics intact. Each completed nonempty operation increments the operation count; a valid torn operation also counts as started. Zero-length operations, rejected calls, and a cut before the operation do not count. A cut after completion still counts the operation, even though the call returns `FSIM_STATUS_POWER_CUT`. A torn operation and a failed operation are charged the full nominal operation time because the model does not estimate their physical interruption phase. The simulator checks time and counter overflow before changing flash bytes, so an overflowing operation returns `FSIM_STATUS_COUNTER_OVERFLOW` without changing device state.

## Clean power cuts

`fsim_device_arm_clean_cut` takes a future one-based operation index and uses `choice_pick(..., 2, ...)` to select phase `0` (before the operation) or `1` (after it completes). A before-cut operation changes no bytes, counters, or timing. An after-cut operation completes fully and updates counters before returning `FSIM_STATUS_POWER_CUT`. Read, program, and erase calls then return `FSIM_STATUS_DEVICE_INTERRUPTED`. Statistics and image saving remain available for inspection. `fsim_device_reopen` clears the pending cut and interruption state while preserving flash bytes and erase counters; loading a saved image also creates an open device.

## Torn operations and weak sectors

`fsim_device_arm_torn_program` and `fsim_device_arm_torn_erase` support the generic NOR profile and schedule a matching operation at a future one-based operation index. A different operation at that index is rejected without advancing the count. Torn program completes the selected prefix of program units, then records an old, programmed, or unstable result for each eligible transition in the interrupted unit; later units remain unchanged. Torn erase chooses a state for every bit in its target sector and marks that sector weak. Both valid torn operations count as started, update nominal time, and return `FSIM_STATUS_POWER_CUT`; a later flash operation requires `fsim_device_reopen`.

A choice driver attached with `fsim_device_set_choice_driver` resolves programming and reading. Programming a weak sector with eligible `1` to `0` transitions takes each transition's outcome from the attached driver: unchanged, complete, or unstable. Reading a marked unstable bit takes its value from the driver; each bit chooses zero or one anew for that read, and the selected observation is not written back. Without an attached driver those cases return `FSIM_STATUS_CHOICE_ERROR`. A full sector erase clears the weak marker and unstable-bit masks. `fsim_device_save_image` writes image format v2, which stores these markers, and `fsim_device_load_image` reads the same format. `fsim_device_save_image` refuses a device in resolution at first access, because the format does not hold its deferred bits. Choice drivers supplied to fault arming or attached to the device remain caller-owned. A clean cut draws its phase from its driver when it is armed; a driver supplied to arm a torn fault must remain valid until the scheduled operation runs.

## Program capture

`fsim_device_arm_program_capture` arms a capture at a future one-based operation index. When the device reaches a program request with that index, it copies the request and the state before it, refuses the request with `FSIM_STATUS_POWER_CUT`, and stays interrupted: no byte changes and no operation is counted. The copy holds the flash bytes, the unstable, deferred and last-read markers, the weak-sector flags, the erase counts, the counters, the value-change count and the last operation status. `fsim_device_restore_program_capture` returns the device to that copy with power on and no torn fault armed, and it keeps the copy, so a device can be restored before each replay. `fsim_device_replay_program_capture` applies the copied request as a torn program at the captured index, with the given torn choices and the device's attached driver for the other draws; it behaves as an armed torn program followed by the same request. A replay that starts from a restored copy therefore gives the same flash bytes, counters and status as a torn program run from the state before the request.

## Board profiles, program pages and end of life

`flashsim/board.h` declares the four boards of the [fault model](fault-model.md#board-profiles): `fsim_board_esp32_spi_nor` (`esp32-spi-nor`), `fsim_board_nrf52_flash` (`nrf52-flash`), `fsim_board_stm32f407_16k_sectors` (`stm32f407-16k-sectors`) and `fsim_board_stm32f407_128k_sectors` (`stm32f407-128k-sectors`). A board holds a name, a geometry, a timing and a profile. `fsim_board_find` returns the board of a name, and `fsim_board_create_device` creates a device with the geometry and the profile of a board and sets its timing. All four boards use the functions of the generic NOR profile, so torn faults, weak sectors and the state digest work on them.

A profile can set four options, none of which the generic NOR profile sets. `erase_starts_with_pre_program` makes a torn erase draw a phase first, and `program_settles_unstable_bits` makes a completed program settle the unstable bits for which it requests 0 ([fault model](fault-model.md#faults)). `program_page_bytes` is the program page, or 0 for none: a program that starts and ends in different pages returns `FSIM_STATUS_INVALID_ARGUMENT` and changes nothing, after the range and alignment checks. Device creation returns `FSIM_STATUS_INVALID_GEOMETRY` for a page that is not a multiple of the program unit or does not divide the sector. `endurance_erases` is the number of erases of a sector after which each erase or program of that sector draws the end-of-life outcome described in the [fault model](fault-model.md#faults), or 0 for none. Such an operation needs an attached choice driver; without one it returns `FSIM_STATUS_CHOICE_ERROR` and changes nothing. `fsim_device_save_image` returns `FSIM_STATUS_UNSUPPORTED_PROFILE` for a device whose profile sets any of the four, because the image does not hold them.

An operation that the end-of-life outcome fails returns `FSIM_STATUS_OPERATION_FAILED`, which stands for the fail flag of the chip ([fault model](fault-model.md#evidence-and-limits)). The device stays powered, and the operation is counted. `fsim_device_get_last_operation_status` returns the status of the last counted operation: OK, the power-cut status, or the operation-failed status. A callback attached with `fsim_device_set_operation_observer` reads it to learn the status of the operation it is told about.

An adapter maps the operation-failed status as it maps any status other than OK, to the error of its library: `LFS_ERR_IO` for littlefs, `SPIFFS_ERR_INTERNAL` for SPIFFS, `-1` for the FAL calls of FlashDB, `-EIO` for Zephyr NVS, `ESP_ERR_FLASH_OP_FAIL` for the partition calls of ESP-IDF NVS, and `FKV_PORT_ERROR` for the flash port of the engine.

## Resolution at first access

`fsim_device_resolve_at_first_access` switches a device to resolution at first access, which the [fault model](fault-model.md#resolution-at-first-access) describes. The call takes the largest number of value changes that the device may make over its life, counted over all its unstable bytes together. It returns `FSIM_STATUS_INVALID_ARGUMENT` for a NULL device and for a device that has run an operation. A reopen keeps the mode, the deferred bits and the value-change count.

In this mode a read, program or torn erase that needs a draw while no driver is attached returns `FSIM_STATUS_CHOICE_ERROR` and changes nothing. The draws come from the driver attached with `fsim_device_set_choice_driver`.

`fsim_device_get_byte_state` copies the state of one byte: its stored value, its unstable mask, its deferred mask and the value that its reads last drew for its unstable bits in resolution at first access (`FSIM_LAST_READ_NONE`, `FSIM_LAST_READ_ZERO` or `FSIM_LAST_READ_ONE`; none until a read draws one and after the byte's sector is erased). The query is not an operation: it changes nothing, draws no choice, and no counter, clock, armed fault or observer sees it, so a tool can watch the bytes of an interrupted program between the operations of a run. It is allowed on an interrupted device. It returns `FSIM_STATUS_INVALID_ARGUMENT` for NULL inputs and `FSIM_STATUS_OUT_OF_RANGE` for an address at or past the end of the device, and leaves its output unchanged on failure.

`fsim_device_settle_read_unstable_bytes` settles each byte that has a last read value: its unstable bits take the value opposite to the one that its last read drew (a last value of `FSIM_LAST_READ_ZERO` sets them, `FSIM_LAST_READ_ONE` clears them) and stop being unstable, and the byte's last value is cleared, so later reads return the settled value without a draw. It stores the number of settled bytes. A byte whose unstable bits no read has covered keeps its state, and so do the deferred bits of a settled byte. Like the byte-state query it is not an operation: no counter, clock, armed fault or observer sees it, it draws no choice, and it leaves the value-change count as it is. It is allowed on an interrupted device. It returns `FSIM_STATUS_INVALID_ARGUMENT` for NULL inputs and leaves the count unchanged on failure.

`fsim_device_get_state_digest` writes a 64-bit FNV-1a digest of the state that later outcomes depend on: the stored bytes, the unstable and deferred masks, the last read values, the weak-sector flags, the value-change count, the count of mixed bytes when it is not zero and the interrupted flag; for a device that resolves erases at first access also the erase bases and the deviation count, and for a device that holds reads the hold of every byte. Operation counts and simulated time are left out. It returns `FSIM_STATUS_INVALID_ARGUMENT` for NULL inputs.

## Operation observer

`fsim_device_set_operation_observer` attaches a callback that receives every flash operation when it
completes: its one-based index, its kind (read, program, or erase), and its byte address and length.
An erase reports the first byte and the size of its sector. The counters already include the operation
when the callback runs. Rejected calls and operations that fail before completion are not reported. A
clean cut before an operation leaves it unreported, because it never runs; a clean cut after an
operation, a torn program, a torn erase and a failed operation count the operation, and the callback
reports it. The status of the reported operation is the one that `fsim_device_get_last_operation_status`
returns inside the callback. The scanner uses the observer to record the operations of an
uninterrupted update. `fsim_device_get_operation_observer` returns the attached observer and its
context, NULL for both when none is attached, so a caller that attaches its own observer can give
back the one it replaced; the scanner's placement tracker does this for the operations of a put.

## Trace replay

`fsim_trace_replay` reads the `flash_operation` records of a trace ([record schema](record-schema.md#flash-operation-record)), one per line, and applies them in order to a device that the caller created, with the timing that the caller set. A record whose result is 0 is applied: a read reads its range, a program writes zero bytes over its range, and an erase erases its sector, because a record holds no payload bytes. A record whose result is not 0 is counted and not applied, because its partial effect is not in the record. The replay reproduces the operation count, the simulated time and the erase counter of each sector of a run, and not its flash bytes.

The replay stops at the first record that fails and returns its status: `FSIM_STATUS_INVALID_TRACE` for a line that is not a record, an operation index or a length of 0, and an erase that is not one whole sector; `FSIM_STATUS_IO_ERROR` for a stream that cannot be read; and the device's own status for an operation that the device refuses (`OUT_OF_RANGE`, `ALIGNMENT`, `COUNTER_OVERFLOW`, `DEVICE_INTERRUPTED`). Its summary holds the counts of the records handled, the failing record included in `record_count`. `fsim_trace_write_replay_result` writes the [`trace_replay_result` record](record-schema.md#trace-replay-result-record) of a finished replay.

## Library boundaries

The table covers littlefs, the Zephyr flash API and FlashDB; the documents of the other adapters state their flash interfaces.

| Caller | Address and operation contract | Adapter mapping |
|---|---|---|
| littlefs | The block-device callbacks receive a block number, an offset within that block, and a length. Read and program lengths follow `read_size` and `prog_size`; erase targets one whole configured block. Callback success is zero and errors are negative. | Compute `block * block_size + offset` with overflow checks. Map a block erase to the simulator's sector erase. `sync` succeeds because simulator writes take effect immediately in host memory. |
| Zephyr flash API | Addresses and lengths are byte-based. Reads have no alignment restriction. Writes require offset and length multiples of the driver write-block size. Erases use byte offset and size accepted by the flash page layout. The API returns zero or a negative errno value. | Pass byte offsets through after checking the selected profile's write and erase alignment. Convert simulator errors to Zephyr errno values. |
| FlashDB FAL | FAL partition operations use byte offsets relative to a partition. Read, write, and erase return the number of bytes processed or a negative error. The FAL flash device also supplies its base, length, erase-block size, and operation callbacks. | FAL checks the partition-relative range and adds the partition offset before it calls the device operations. The adapter's read, write and erase receive that device offset, refuse a negative offset, and return 0 on success or -1; erase also refuses a range that is not whole sectors of the partition. FlashDB treats a negative result as an error. |

The littlefs callback and configuration contracts are defined in the [pinned `lfs.h`](https://github.com/littlefs-project/littlefs/blob/v2.11.3/lfs.h); file writes reach storage at `sync` or `close`, and its README documents power-loss atomicity of POSIX-like operations ([littlefs README](https://github.com/littlefs-project/littlefs/tree/v2.11.3)). Zephyr documents the byte-addressed flash API, unaligned reads, write-block alignment, and device page layout in its [Flash API](https://docs.zephyrproject.org/latest/doxygen/html/group__flash__interface.html). FlashDB uses the [RT-Thread Flash Abstraction Layer](https://github.com/RT-Thread-packages/fal/blob/master/docs/fal_api_en.md), whose partition operations are relative to the partition and report processed byte counts.

## Error and ownership rules

- Public errors are negative, stable module enum values; success is zero.
- Device creation clears its output handle before validating the other arguments.
- A zero-length read or program is a no-op when its address is in range and aligned; a null buffer is accepted only for a zero-length operation.
- An error result never transfers ownership of a buffer or device.
- Each allocated device has one caller and one matching destroy operation.
- An adapter validates its own input before converting addresses or lengths.
- No adapter assumes that all flash devices share the generic NOR program, erase, or alignment rules.
