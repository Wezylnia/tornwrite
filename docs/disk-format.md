# flashkv Disk Format v1

> Status: specification of the format implemented by the `flashkv` engine.

This document defines the bytes that the `flashkv` engine writes to flash and how it reads them back.
Sizes are in bytes. Every multi-byte number is little-endian, written and read through the codec
functions, so the layout does not depend on the host.

## Checksum

Checksums are CRC32C (Castagnoli):

- reflected polynomial `0x82F63B78`;
- initial value `0xFFFFFFFF`, final XOR `0xFFFFFFFF`.

Check values: the ASCII string `123456789` gives `0xE3069283`; 32 zero bytes give `0x8A9136AA`;
32 bytes of `0xFF` give `0x62A8AB43`; the empty input gives `0x00000000`.

## Programming granularity

Every structure occupies a whole number of program units (`program_unit_bytes`). The padding that
rounds a structure up to a program unit is never programmed, so it keeps the erased value `0xFF`.
Each record is written with one program call.

## Sector header (16 bytes)

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 4 | magic | `46 4B 56 31` (`FKV1`) |
| 4 | 1 | format version | `1` |
| 5 | 1 | flags | bit 0: snapshot sector; other bits `0` |
| 6 | 2 | padding | `00 00` |
| 8 | 4 | sector sequence number | at least 1 |
| 12 | 4 | header CRC32C | over bytes 0 to 11 |

A sector is in exactly one class:

- **Erased:** all 16 header bytes are `0xFF`.
- **Valid:** the magic, the version, the zero padding, the defined flags, and the CRC all match.
- **Garbage:** anything else.

## Record (12-byte header, then key and value)

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | record type |
| 1 | 1 | key length |
| 2 | 2 | value length |
| 4 | 4 | transaction number (at least 1) |
| 8 | 4 | record CRC32C over bytes 0 to 7, then the key, then the value |
| 12 | key length | key bytes |
| 12 + key length | value length | value bytes |

Record types:

| Type | Code | Key length | Value length | Value |
|---|---|---|---|---|
| PUT | `0x01` | 1 to `FKV_MAX_KEY_BYTES` | 0 to `FKV_MAX_VALUE_BYTES` | user data |
| DELETE | `0x02` | 1 to `FKV_MAX_KEY_BYTES` | 0 | none |
| COMMIT | `0x03` | 0 | 4 | number of PUT and DELETE records of the transaction in this sector (u32) |
| SEAL | `0x04` | 0 | 0 | none; the transaction number is that of the last committed transaction |

A slot whose first 12 bytes are `0xFF` is **empty**: the clean end of the log. A slot with fewer than
12 bytes left in the sector is empty when all of those bytes are `0xFF`, and torn otherwise.

A record is **valid** when all of these hold: its type is defined; its lengths are within the limits
of its type; it fits in the sector; its CRC matches. Any other record is **torn**: the unclean end of
the log.

## Transactions and commit

A transaction is a sequence of PUT and DELETE records followed by one COMMIT, all in one sector. A
transaction is **committed** when a valid COMMIT with the same transaction number is read and its count
equals the number of valid records of that transaction read before it. A record whose transaction
number differs from the following records, or any unread tail of the sector, discards the pending
records.

## Write protocol

1. A transaction fits in one sector. Its PUT and DELETE records are written in order, then its COMMIT.
   If the active sector has no room, a new sector is allocated first.
2. The call that writes the COMMIT returns success only after the COMMIT program call succeeds. That is
   the durability point.
3. The first write of a session starts with a snapshot. A session starts at open or format. Before any
   write, the engine allocates a new snapshot sector and writes every live key as a PUT record in
   ascending key-byte order, then a COMMIT. The requested transaction follows. No program call ever
   targets a sector that a previous session wrote.
4. Sector allocation picks the lowest-indexed sector outside the live chain. The sector is erased
   completely, then its header is written. Its sequence number is one more than the largest sequence
   number of any valid header read. If no sector is free, the result is `NO_SPACE`.
5. A transaction number is one more than the largest transaction number read. The snapshot is a
   transaction too.
6. `close` writes a SEAL record when the session has written to a sector and the last record there is
   not a SEAL. When the active sector has no room for the seal, a new sector is allocated first, as for a
   transaction. The seal carries the number of the last committed transaction.
7. A `program` or `erase` error closes the store.

## Recovery (open)

1. Every sector header is read and classified.
2. Each valid sector is read from its first record. A record is read once. Reading stops at an empty
   slot, at the end of the sector, or at the first torn record; the sector's end is then **clean** or
   **unclean** accordingly.
3. The starting sector is the valid sector with the snapshot flag and the largest sequence number whose
   snapshot transaction is committed; if there is none, the valid sector with the smallest sequence
   number. The live chain holds the valid, non-snapshot sectors whose sequence number is larger than the
   starting sector's.
4. The committed transactions of the chain are applied to RAM in sequence and record order. Verified
   bytes are copied into RAM; flash is not read again.
5. When the last sector of the chain ends clean and its last valid record is SEAL, nothing else is done.
   Otherwise, if the chain is not empty, the snapshot of step 3 of the write protocol is written before
   `open` returns. If that snapshot cannot be written, `open` fails and the store stays closed.
6. With no valid sector, the store opens empty. Garbage sectors count as free and are erased before use.
7. Recovery writes nothing except in step 5. An interrupted snapshot leaves the old chain intact, and
   the next open reaches the same decision or a completed snapshot.

## Geometry validation

`open` and `format` refuse a geometry with `INVALID_ARGUMENT` unless all of these hold:

- `program_unit_bytes` is 1, 2, 4, 8, 16 or 32;
- `sector_size_bytes` is a multiple of `program_unit_bytes`;
- `2 <= sector_count <= FKV_MAX_SECTORS`;
- a full snapshot (header, `FKV_MAX_KEYS` largest PUT records, and a COMMIT) and the largest
  transaction (`FKV_MAX_TRANSACTION_OPERATIONS` largest records, and a COMMIT) each fit in one sector
  together with the sector header.

With the default capacities, 4096-byte sectors are accepted and 256-byte sectors are refused.
