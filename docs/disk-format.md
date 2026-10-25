# flashkv Disk Format v2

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
Each record and each anchor record is written with one program call.

## Sector header (16 bytes)

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 4 | magic | `46 4B 56 31` (`FKV1`) |
| 4 | 1 | format version | `2` |
| 5 | 1 | flags | bit 0: snapshot sector; other bits `0` |
| 6 | 2 | padding | `00 00` |
| 8 | 4 | sector sequence number | at least 1 |
| 12 | 4 | header CRC32C | over bytes 0 to 11 |

A sector is in exactly one class:

- **Erased:** all 16 header bytes are `0xFF`.
- **Valid:** the magic, the version, the zero padding, the defined flags, a sequence number of at
  least 1, and the CRC all match.
- **Garbage:** anything else.

Only data sectors have a header. The anchor sectors do not.

## Anchor sectors and anchor records

The last two sectors of the device, `N - 2` and `N - 1`, are the **anchor sectors**. The other `N - 2`
sectors are the **data pool**, numbered `0` to `N - 3`. Records, headers and allocation use the data
pool only.

An anchor record names a snapshot sector of the data pool:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | sequence number of the snapshot (u32) |
| 4 | 4 | index of the snapshot's data sector (u32) |
| 8 | 4 | CRC32C over bytes 0 to 7 |

The anchor records of an anchor sector are programmed one after another from offset 0, each in a slot
of 12 bytes rounded up to the program unit. The padding of a slot stays `0xFF`. A slot is:

- **empty** when all its bytes are `0xFF`;
- **valid** when its CRC matches and its sector index is below `N - 2`;
- **torn** otherwise.

The **active anchor sector** holds the newest valid anchor. When it has no empty slot left, the other
anchor sector is erased and becomes the active one. The erase never removes the newest anchor, which is
in the active sector.

`format` ends by appending the **initial anchor**: sequence `0`, data sector `0`. Its 12 bytes are
`00 00 00 00 00 00 00 00 8A B2 28 8C`.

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
of its type; its transaction number is at least 1; it fits in the sector; its CRC matches. Any other
record is **torn**: the unclean end of the log.

## Transactions and commit

A transaction is a sequence of PUT and DELETE records followed by one COMMIT, all in one sector. A
transaction is **committed** when a valid COMMIT with the same transaction number is read and its count
equals the number of valid records of that transaction read before it. A record whose transaction
number differs from the following records, or any unread tail of the sector, discards the pending
records.

## Write protocol

1. A transaction fits in one sector. Its PUT and DELETE records are written in order, then its COMMIT.
   If the active sector has no room, a new sector is allocated first; when the live chain already has
   as many sectors as the chain limit, the write compacts the chain first (point 8).
2. The call that writes the COMMIT returns success only after the COMMIT program call succeeds and,
   for a snapshot, after its anchor is appended ("Anchors"). That is the durability point.
3. The first write of a session starts with a snapshot. A session starts at open or format. Before any
   write, the engine allocates a new snapshot sector and writes every live key as a PUT record in
   ascending key-byte order, then a COMMIT. The requested transaction follows. When the open that
   started the session wrote a snapshot (see "Durable decision on open"), that snapshot is the
   session's first write, and later writes append to its sector. No program call ever targets a
   sector that a previous session wrote.
4. Sector allocation picks the first sector after the most recently allocated one, in cyclic order
   over the data pool, that is outside the live chain and has not failed in this session. After
   `format` the first allocation takes sector 0. The sequence reservation of "Anchors" is checked
   first. The sector is erased completely, then its header is written with the next sequence number.
   If no sector is free, or the sequence number would pass `0xFFFFFFFF`, the result is `NO_SPACE`.
5. A transaction number is one more than the largest transaction number read. The snapshot is a
   transaction too, so the first write of a session and a write that compacts need two numbers, and a
   seal that compacts needs one. When the numbers a write needs would pass `0xFFFFFFFF`, the write
   returns `NO_SPACE` before any program or erase call, and the store stays open. Numbers never wrap.
6. `close` writes a SEAL record when the session has written to a sector and the last record there is
   not a SEAL. When the active sector has no room for the seal, a new sector is allocated first, and
   compacted first, as for a transaction. The seal carries the number of the last committed
   transaction.
7. A sector whose `erase` or `program` fails is marked failed for the rest of the session, and
   allocation skips it, and the unanchored flag is set ("Anchors"). A failing erase moves the
   allocation to the next free sector. A failing header program uses up its sequence number: a
   snapshot sector moves to the next free sector, since it starts a chain of its own, and a chain
   sector moves the whole write, since the next sector's number would not follow the chain's and
   recovery would end the chain before it. A chain sector that fails is redone as a snapshot in the
   next free sector, so the write never depends on a sector that failed. A failing record also moves
   the whole write to another sector: a snapshot is written again, and a transaction or a seal is
   written after a compaction, with a new transaction number. When no sector is left, the write
   returns `FLASH_ERROR` and closes the store. The marks are kept in RAM only: after a reopen, a
   failing sector fails again at its next erase or program. Each failing sector adds at most the work
   of one write to the call, as `fkv_worst_case_cost` reports it.
8. **Compaction.**
   - The reserve is 1 when a full snapshot and the largest transaction fit together in one sector with
     its header, and 2 otherwise.
   - The chain limit is the smaller of `FKV_MAX_CHAIN_SECTORS` (`flashkv/config.h`) and the data pool
     minus 1 minus the reserve. The data pool has `N - 2` sectors.
   - When a transaction or a seal needs a sector and the live chain already has as many sectors as the
     chain limit, the engine first writes a snapshot of the live entries into a newly allocated sector,
     as the first write of a session does. Once its COMMIT is written, that sector is the whole live
     chain and the sectors of the old chain are free. The transaction or the seal then goes into the
     snapshot's sector, or into one more allocated sector when it does not fit there.
   - The first write of a session never compacts: its snapshot already starts a chain of one sector.
   - A write therefore writes at most one snapshot, erases at most two data sectors and writes at most
     two sector headers.
   - Allocation in cyclic order erases the sectors in turn. Every live entry is rewritten at each
     compaction, so no sector keeps data while the others wear.

## Anchors

Anchors are appended to the active anchor sector. Three rules govern them.

1. **Snapshot anchor.** When a snapshot's COMMIT is written, the engine appends an anchor naming that
   snapshot: its sequence number and its data sector.
2. **Sequence reservation.** Let `L` be the chain limit and `W = 2L + 2`. Before a write allocates a
   sector, when the next sequence number lies more than `W` above the sequence of the newest valid
   anchor, the engine appends a reservation anchor first:
   - for a snapshot, the anchor names the empty state before it: sequence `next - 1`, and the sector
     that the snapshot takes;
   - for a chain sector, the anchor names the newest committed snapshot, or the empty state when no
     snapshot is committed.
   The sequence numbers of a write therefore stay within `W` of the newest anchor. A reservation
   anchor that fails returns `FLASH_ERROR` before the sector is allocated.
3. **Unanchored flag.** The engine keeps one flag in RAM. It is set when a data sector write fails,
   when an anchor program fails, and when an anchor sector erase fails. It is cleared when an anchor
   is appended.

A snapshot whose anchor append fails is acknowledged only when the flag was clear at its COMMIT. The
older anchor then reaches it, because no failed sector lies between that anchor and the snapshot.
Otherwise the write returns `FLASH_ERROR` and closes the store. The snapshot of `open` must be
anchored: when its anchor fails, `open` fails.

## Recovery (open)

1. **Anchor slots.** Every slot of both anchor sectors is read and classified. The newest valid anchor
   and the previous valid anchor are kept. A torn slot, or no valid anchor, makes the open run the full
   scan of point 4.
2. **Walk from the newest anchor.** The walk starts at the sector that the newest anchor names, sector
   `i` with sequence `a`. Sector `i` must hold a valid snapshot header with sequence `a` or `a + 1`.
   The next sectors are read in cyclic index order; each joins when its sequence number is one more than
   the previous sector's. The walk stops at the first sector that does not join. When that sector is
   not erased, the open sets the unanchored flag. The sectors that join are read as in point 5.
3. **Walk from the previous anchor.** When the walk of point 2 reads no acknowledged snapshot, the walk
   starts from the previous valid anchor, as point 2 does.
4. **Full scan.** When neither walk reads an acknowledged snapshot, or when point 1 found no valid
   anchor, the open reads every sector header. The valid sectors are ordered by sequence number; the
   sector index breaks ties. The newest acknowledged snapshot starts the chain, and the chain joins
   sectors whose sequence numbers continue by one. The chain ends at the first sequence gap and after a
   sector that ends in a torn record.
5. **Reading and applying.** A record is read at its exact size, so every byte of a record is read
   once. Reading a sector stops at an empty slot, at the end of the sector, or at the first torn record.
   The acknowledged transactions of the chain are applied to RAM in sequence order, and in record order
   within a sector. Verified bytes are copied into RAM; flash is not read again.
6. **Acknowledgement.** A transaction is acknowledged when its COMMIT is read and the count in the COMMIT
   equals the number of PUT and DELETE records of that transaction read so far. A record of another
   transaction, a SEAL, or the end of the sector discards the records read without a COMMIT. While the
   search of point 4 tests a snapshot sector, its PUT records are applied to the entry table as they
   are read. When the first COMMIT of that sector does not match, or the sector ends before one, the
   entry table is cleared and the search goes on with the next older snapshot sector.
7. **Numbering.** An open that walks from an anchor numbers the next sequence number as the anchor's
   sequence plus `W + 1`. A full scan numbers it as the largest valid header sequence plus one. The next
   transaction number is one more than the largest transaction number of the records read.
8. Garbage sectors count as free and are erased before use. With no valid sector, the store opens empty.
9. `open` returns `CAPACITY` and leaves the store closed when a chain transaction holds more PUT and
   DELETE records than `FKV_MAX_TRANSACTION_OPERATIONS`, or when the recovered state holds more than
   `FKV_MAX_KEYS` keys. The engine's own writes never produce either.
10. Recovery itself only reads. What `open` writes after it is described in the next section.
11. Each anchor slot is read once, and each data sector at most once. An anchored walk reads only the
    sectors whose sequence numbers lie within `W` of the anchor. A full scan reads every sector once
    from its first record slot to its end, whatever the flash holds; `fkv_worst_case_cost` gives this
    bound in calls and bytes.

The walk reads only sectors that have not been allocated again since the anchor. Allocation takes
sectors in cyclic order, and the reservation keeps the sequence numbers of a walk within `W`; the
geometry rule of "Geometry validation" keeps the data pool larger than `2L`.

## Durable decision on open

The last COMMIT of the chain may hold unstable bits, and two opens can read such a COMMIT
differently. `open` therefore records its reading on cleanly programmed flash before it returns:

1. The last valid record of the chain is the last valid record of its last sector that holds one; a
   sector with only its header holds none. When that record is a SEAL and the last sector of the
   chain ends at an empty slot or at the end of the sector, the last session ended cleanly and
   `open` writes nothing.
2. Otherwise, when the chain is not empty, `open` writes a snapshot of the recovered state, as the
   first write of a session does (write protocol 3 and 4), appends its anchor, and returns only after
   the COMMIT and the anchor are written. The snapshot's sector is then the whole live chain, and the
   session has started: the next write appends to that sector, and `close` seals it.
3. The snapshot needs a sequence number and a transaction number. When either counter is used up,
   or no sector is free, `open` returns `NO_SPACE` before any write and the store stays closed. A
   store whose last session ended with a seal needs neither and opens.
4. A sector that fails while the snapshot is written is handled as in point 7 of the write protocol.
   When no sector is left, or the anchor of the snapshot cannot be appended, `open` returns
   `FLASH_ERROR` and the store stays closed.
5. With no acknowledged snapshot the chain is empty, and `open` writes nothing.

## Format

`format` reads every sector header first. It erases the anchor sectors, then the valid data sectors in
ascending order of sequence number and then index, then every other data sector. It appends the
initial anchor last. A cut before the initial anchor leaves no valid anchor, and the open then runs the
full scan, which finds the old state or the empty store.

## Geometry validation

`open` and `format` refuse a geometry with `INVALID_ARGUMENT` unless all of these hold:

- `program_unit_bytes` is 1, 2, 4, 8, 16 or 32;
- `sector_size_bytes` is a multiple of `program_unit_bytes`;
- `2 <= sector_count <= FKV_MAX_SECTORS`;
- a full snapshot (header, `FKV_MAX_KEYS` largest PUT records, and a COMMIT) and the largest
  transaction (`FKV_MAX_TRANSACTION_OPERATIONS` largest records, and a COMMIT) each fit in one sector
  together with the sector header. They do not have to fit together: when they do not, the first
  write of a session puts its transaction into a new sector after the snapshot sector;
- the chain limit is not below the reserve: the chain limit is computed on the data pool of `N - 2`
  sectors (write protocol 8), so at least 3 sectors with a reserve of 1, and 5 with a reserve of 2;
- the data pool holds more than twice the chain limit, `N - 2 > 2L`, so that the walk of "Recovery"
  point 2 and the reuse of sectors do not meet.

With the default capacities, 4096-byte sectors are accepted at 5 sectors and at 11 or more sectors, and
refused at 6 to 10. 2976-byte sectors, which need a reserve of 2, are accepted at 7 sectors and at 11 or
more, and refused at 5, 6 and 8 to 10.

The engine reads byte ranges at any offset, without alignment to a read unit. The `flashsim` port
(`flashkv_port_from_device`) therefore refuses a device whose read unit is not one byte.
