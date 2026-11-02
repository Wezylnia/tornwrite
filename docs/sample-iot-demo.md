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

## Scope

- Sensor records use the key-value API.
- The demo program runs on flashsim; it has no start-up check on an emulated board.
