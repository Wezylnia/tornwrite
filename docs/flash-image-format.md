# Flash Image Format

Images store simulator geometry, profile identity, operation count, sector erase counters, weak-sector flags, unstable-bit masks, and flash bytes. All multi-byte integers use explicit little-endian encoding. C structures are never copied directly to or from an image.

This document describes image format version 2. Save and load use this version and support profile identifier `1` (generic NOR); an image of any other version returns `INVALID_IMAGE`. Saving a device with another in-memory profile, or with the generic bit rules and a program page, an endurance, a pre-program erase or a program that settles unstable bits, none of which the image stores, returns `UNSUPPORTED_PROFILE`; loading an image with an unknown, otherwise valid profile identifier returns the same status.

## Header

The header is exactly 48 bytes.

| Offset | Size | Field | Encoding |
|---:|---:|---|---|
| 0 | 4 | Magic | ASCII `FSDI` |
| 4 | 2 | Version | Unsigned integer `2` |
| 6 | 2 | Header size | Unsigned integer `48` |
| 8 | 4 | Sector size in bytes | Unsigned integer |
| 12 | 4 | Sector count | Unsigned integer |
| 16 | 4 | Read unit in bytes | Unsigned integer |
| 20 | 4 | Program unit in bytes | Unsigned integer |
| 24 | 4 | Profile identifier | `1` means generic NOR |
| 28 | 8 | Accounted nonempty operation count | Unsigned integer; torn operations are counted |
| 36 | 8 | Flash data size in bytes | Must equal sector size times sector count |
| 44 | 4 | Header CRC32C | Covers bytes 0–43 |

## Body

The body contains, in order:

1. One unsigned 64-bit little-endian erase counter per sector.
2. One weak-sector flag byte per sector; only `0` and `1` are valid.
3. One unstable-bit mask byte per flash byte; each set bit marks that bit as unstable.
4. Exactly `flash_data_size_bytes` raw flash bytes.
5. A four-byte little-endian CRC32C over all preceding body fields.

The length is `48 + 8 * sector_count + sector_count + 2 * flash_data_size_bytes + 4`. The loader checks arithmetic before calculating the expected length and rejects truncated or extended images.

## Validation

CRC32C uses the reflected Castagnoli polynomial `0x82F63B78`, initial value `0xFFFFFFFF`, and final XOR `0xFFFFFFFF`. Unknown magic, version, or header size, inconsistent geometry, invalid weak-sector flags, a truncated or extended file, arithmetic overflow, or a CRC mismatch returns `INVALID_IMAGE` without returning a device. An unknown profile identifier returns `UNSUPPORTED_PROFILE` without returning a device.

Choice-driver state, workload state, wall-clock time, timing-model parameters, and pending fault schedules are not part of the flash image. The image stores weak and unstable markers so a saved fault image retains their effects after loading. Future profile identifiers are appended and never reused. Any layout change requires a new image-format version.
