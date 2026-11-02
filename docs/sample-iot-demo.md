# Sample IoT Application

The sample application records periodic sensor readings, device settings and an event log on the
engine's public API (`fkv_*`). It takes its flash port from the caller, and its demo program runs
it on a simulated flash of the comparison geometry: 16 sectors of 4096 bytes, one-byte reads and
programs.

## Records

| Record | Key | Value |
|---|---|---|
| Sensor reading | `sensor/` and the eight lowercase hexadecimal digits of the sample number | 4 bytes, little-endian, in hundredths of a degree |
| Event | `event/` and the same digits, on every fourth sample number | the text `sample recorded` |
| Setting | `setting/` and a name of up to 8 bytes | a text of up to 64 bytes |

Keys are at most 16 bytes, the engine's `FKV_MAX_KEY_BYTES`. The simulated reading of sample `n` is
`2000 + (n * 37) mod 500` hundredths of a degree, so the readings lie between 20.00 and 24.99 C.

## Demo program

Run `build/gcc/demo/sample_iot/sample_iot_demo`. It records 24 cycles, closes the store, reopens it as
after a restart, and prints:

```
period_s=60
sensor readings: 24, events: 6
last reading: sequence 23, 23.51 C
```

## Tests

`tests/demo/sample_iot/test_sample_iot.c` (CTest `demo.sample_iot`) checks the readings and events of
literal sample numbers, the wrap of the reading at the span, the setting read-back, the absent
sample, a NULL store, and that the readings and events survive a close and a reopen.

## Power cuts on the STM32F407 in Renode

`platforms/freertos/programs/sample-iot-power-cuts` runs the sample application on the flash of the
STM32F407 board. `emulation/renode/run-sample-iot-power-cuts.sh [CUTS]` runs it in Renode 1.17.0 with
CUTS power cuts (five by default) and exits 0 only when the run passes.

A power cut is a reset of the emulated board at a random instant. The flash contents are kept. After
the reset, the runner sets the vector table offset register of the core to the flash base, and the
stack pointer and the program counter to the values of the flash vector table, as a reset that boots
from flash does. The cut instants come from a fixed seed, so a run repeats. Each cut falls 180 to 239
milliseconds after the start before it.

Each start opens the store, checks it, prints the result on USART2, and resumes recording at the last
recovered reading, which it writes again together with its event. The start-up check
(`sample_iot_check_start_up`) holds the store to these rules:

- The recovered readings are the cycles from 0 up to the first absent one, and each has its expected
  value. No reading follows the first absent one.
- Every event of a fourth sequence number below the recovered readings holds the text
  `sample recorded`. The event of the last recovered reading may be absent, since a cut can fall
  between the two records of a cycle.
- The store holds no other event.

The output of the run with five cuts is:

```
sample-iot-power-cuts: start-up readings=0 events=0 last-event-missing=0 intact
sample-iot-power-cuts: start-up readings=2 events=1 last-event-missing=0 intact
sample-iot-power-cuts: start-up readings=6 events=2 last-event-missing=0 intact
sample-iot-power-cuts: start-up readings=9 events=3 last-event-missing=0 intact
sample-iot-power-cuts: start-up readings=12 events=3 last-event-missing=0 intact
sample-iot-power-cuts: start-up readings=16 events=4 last-event-missing=0 intact
sample-iot-power-cuts: complete readings=24 events=6
sample-iot-power-cuts: PASS
```

The runner checks that the number of starts is one more than the number of cuts, that every start
prints `intact`, and that the last start prints the complete line and ends with the application exit
(semihosting reason 0x20026). The starts after a cut read back what the earlier starts wrote, so the
flash contents survive a reset of the running core.

Limits:

- A cut lands between two instructions. Renode's model of the flash completes each program and erase
  at once, so this run never tears a flash write. The torn-write cases are covered by the simulator's
  tests, not by this run.
- The times are the virtual times of Renode, not wall-clock times. The model does not represent the
  supply voltage or the time that a real board takes to start.
- The default run (seed 20261102, five cuts) does not reach the state with a missing last event. The
  host tests of `sample_iot_check_start_up` cover that state.
- Only the STM32F407 board of Renode runs this program.

## Scope

- Sensor records use the key-value API.
- The demo program runs on flashsim. The STM32F407 board of Renode runs the sample application with
  random power cuts and a start-up check at each start (see above).
