# flashkv Disk Format v3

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
rounds a structure up to a program unit is passed to its program call as the erased value `0xFF`, so it stays erased.
Each record and each anchor record is written with one program call.

## Sector header (16 bytes)

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 4 | magic | `46 4B 56 31` (`FKV1`) |
| 4 | 1 | format version | `3` |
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

The **active anchor sector** is the one that the next anchor goes to. After an open it is the anchor
sector that holds the newest valid anchor, or the first anchor sector when no valid anchor exists.
When it has no slot left, one anchor sector is erased before the append:

- when the active sector holds the newest valid anchor, the other anchor sector is erased and becomes
  the active one;
- otherwise the active sector holds no valid anchor, and it is erased in place.

No valid anchor is ever erased.

`format` ends by appending the **initial anchor**: sequence `0`, data sector `0`. Its 12 bytes are
`00 00 00 00 00 00 00 00 8A B2 28 8C`.

## Record (12-byte header, then the payload)

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | record type |
| 1 | 1 | key length (0 for every record type of version 3) |
| 2 | 2 | value length, or payload length (u16) |
| 4 | 4 | transaction number (at least 1) |
| 8 | 4 | record CRC32C over bytes 0 to 7, then the payload |
| 12 | value length | payload: the entries of an operations record, the count of a commit, or nothing |

Record types:

| Type | Code | Key length | Value length | Payload |
|---|---|---|---|---|
| OPERATIONS | `0x05` | 0 | 5 to `FKV_OPERATIONS_MAX_PAYLOAD_BYTES` (672) | one or more entries, see "Operations records" |
| COMMIT | `0x03` | 0 | 4 | number of OPERATIONS records of the transaction in this sector (u32) |
| SEAL | `0x04` | 0 | 0 | none; the transaction number is that of the last committed transaction |

The codes `0x01` and `0x02` of version 2 (PUT and DELETE) are not defined in version 3, so a record
with either code is torn.

A slot whose first 12 bytes are `0xFF` is **empty**: the clean end of the log. A slot with fewer than
12 bytes left in the sector is empty when all of those bytes are `0xFF`, and torn otherwise.

A record is **valid** when all of these hold: its type is defined; its lengths are within the limits
of its type; its transaction number is at least 1; it fits in the sector; its CRC matches; and, for an
operations record, its payload is a sequence of valid entries that fills it exactly. Any other record
is **torn**: the unclean end of the log.

### Operations records

An operations record holds the operations of a write as entries. Each entry is one operation:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | kind: `0x01` put, `0x02` delete |
| 1 | 1 | key length, 1 to `FKV_MAX_KEY_BYTES` (16) |
| 2 | 2 | value length, little-endian: 0 to `FKV_MAX_VALUE_BYTES` (64) for a put, 0 for a delete |
| 4 | key length | key bytes |
| 4 + key length | value length | value bytes |

The kinds `0x01` and `0x02` are entry codes inside an OPERATIONS payload. They are not record types:
the record types of version 3 are the three in the table above, so a record whose type byte is `0x01`
or `0x02` is torn.

An entry is `4 + key length + value length` bytes long, and the largest one is 84 bytes. The payload
of an operations record is its entries in order. A kind other than `0x01` and `0x02`, a key length
outside 1 to 16, a value length above 64, a delete with a value, or an entry that runs past the end of
the payload makes the record torn.

The payload holds at most `FKV_OPERATIONS_MAX_PAYLOAD_BYTES` bytes, which is the entries of one
largest transaction: 8 × 84 = 672 bytes. A record of 12 + 672 bytes is the largest record of the
format.

### Packing

A write packs its entries, in order, into operations records. A record takes the next entries while
its payload stays within the largest payload; the entry that would exceed it starts the next record.
The records of one transaction or snapshot are written into one sector, followed by its COMMIT: the
write checks that all of them fit in the active sector and otherwise takes a new sector, as the write
protocol says.

A record that is not last has a payload above the largest payload less the largest entry, which is
588 bytes, so it holds at least `FKV_MAX_TRANSACTION_OPERATIONS` (8) entries. Hence `n` entries take at
most `ceil(n / 8)` records (`fkv_operations_max_records`), and their bytes are at most each record's
header plus at most `unit_bytes - 1` bytes of padding, and the largest size of all entries
(`fkv_operations_bytes_max`).

Example at a 16-byte program unit: eight puts, each with an 8-byte key and a 4-byte value, are one
record of 12 + 8 × 16 = 140 bytes, programmed as 144 bytes, and a COMMIT of 16 bytes. The transaction
takes 160 bytes in 2 program calls.

## Transactions and commit

A transaction is a sequence of OPERATIONS records followed by one COMMIT, all in one sector. A
transaction is **committed** when a valid COMMIT with the same transaction number is read and its count
equals the number of valid OPERATIONS records of that transaction read before it. A snapshot with no
live key holds no OPERATIONS record, and its COMMIT counts zero. A record whose transaction
number differs from the following records, or any unread tail of the sector, discards the pending
records.

## Write protocol

1. A transaction fits in one sector. Its operations are packed into OPERATIONS records ("Packing"),
   which are written in order, then its COMMIT.
   If the active sector has no room, a new sector is allocated first; when the live chain already has
   as many sectors as the chain limit, the write compacts the chain first (point 8).
2. The call that writes the COMMIT returns success only after the COMMIT program call succeeds and,
   for a snapshot, after its anchor is appended and read back ("Anchors"). That is the durability
   point.
3. A session starts with a snapshot in a newly allocated sector: every live key as an entry, in
   ascending key-byte order, packed into OPERATIONS records, then a COMMIT. `open` writes it ("Durable decision on open"), and later
   writes append to its sector. `format` starts no session, so the first write after it starts with
   that snapshot, and the requested transaction follows. No program call ever targets a sector that a
   previous session wrote.
4. Sector allocation picks the first sector after the most recently allocated one, in cyclic order
   over the data pool, that is outside the live chain and has not failed in this session. After
   `format` the first allocation takes sector 0. The sequence span of "Anchors" is checked first,
   except for the snapshot of `open`. The sector is erased completely, then its header is written with the next sequence number.
   If no sector is free, or the sequence number would pass `0xFFFFFFFF`, the result is `NO_SPACE`.
5. A transaction number is one more than the largest transaction number read. The snapshot is a
   transaction too, so the first write after a format and a write that compacts need two numbers, and
   the snapshot of `open` and a seal that compacts need one. When the numbers a write needs would pass `0xFFFFFFFF`, the write
   returns `NO_SPACE` before any program or erase call, and the store stays open. Numbers never wrap.
6. `close` writes a SEAL record when the session has written to a sector and the last record there is
   not a SEAL. When the active sector has no room for the seal, a new sector is allocated first, and
   compacted first, as for a transaction. The seal carries the number of the last committed
   transaction.
7. A sector whose `erase` or `program` fails is marked failed for the rest of the session, and
   allocation skips it. A failing header program also uses up its sequence number; a failing erase
   does not. A sector that fails while it is allocated for a snapshot is replaced by the next free
   sector, since a snapshot starts a chain of its own. A sector that fails while it is allocated for
   the chain moves the whole write: it is redone as a snapshot in the next free sector, so the write
   never depends on a sector that failed. A failing record also moves
   the whole write to another sector: a snapshot is written again, and a transaction or a seal is
   written after a compaction, with a new transaction number. When no sector is left, the write
   returns `FLASH_ERROR` and closes the store. The marks are kept in RAM only: after a reopen, a
   failing sector fails again at its next erase or program. Each failing sector adds at most the work
   of one write to the call, as `fkv_worst_case_cost` reports it.
8. **Compaction.**
   - The reserve is 1 when a full snapshot and the largest transaction fit together in one sector with
     its header, and 2 otherwise.
   - The chain limit is the least of `FKV_MAX_CHAIN_SECTORS` (`flashkv/config.h`), the data pool minus 1
     minus the reserve, and half the data pool, rounded up, minus 1. The data pool has `N - 2` sectors.
   - When a transaction or a seal needs a sector and the live chain already has as many sectors as the
     chain limit, the engine first writes a snapshot of the live entries into a newly allocated sector,
     as a session starts with. Once its COMMIT is written, that sector is the whole live
     chain and the sectors of the old chain are free. The transaction or the seal then goes into the
     snapshot's sector, or into one more allocated sector when it does not fit there.
   - The first write after a format never compacts: its snapshot starts a chain of one sector.
   - A write therefore writes at most one snapshot, erases at most two data sectors and writes at most
     two sector headers.
   - Allocation in cyclic order erases the sectors in turn. Every live entry is rewritten at each
     compaction, so no sector keeps data while the others wear.

## Anchors

Anchors are appended to the active anchor sector. These rules govern them.

1. **Snapshot anchor.** When a snapshot's COMMIT is written, the engine appends an anchor naming that
   snapshot: its sequence number and its data sector. The snapshot is acknowledged only when that
   append succeeds. When it fails, the write returns `FLASH_ERROR` and closes the store, and `open`
   fails.
2. **Read-back.** After it programs an anchor slot, the engine reads the slot back and compares it
   with the bytes it programmed. A slot that does not read back fails the append with `FLASH_ERROR`.
   The slot of a failed append counts as used, so the next anchor goes to the slot after it. The
   anchor of an open's snapshot, the first after the scan, is the one exception: when its slot reads
   back other bytes, the engine switches the anchor sector as for a full sector ("Anchor sectors and anchor records") and appends
   the anchor once more to the first slot of the erased sector; only when that slot does not read back
   either does the open fail. The open that a cut interrupted wrote its own anchor after a skipped slot
   (rule 3), so the next open skips the same slot and may meet that torn anchor, whose unstable bits
   can read as erased.
3. **Skipped slot.** After an open, the next anchor skips one slot: it goes to the slot after the one
   after the last slot that is not erased, since that slot may hold a program that a cut left
   unstable. An open with no valid anchor applies the same rule to the first anchor sector.
4. **Sequence span.** Let `L` be the chain limit and `D` the number of data sectors, `N - 2`. The span
   is `W = min(2L + 2, D - 1)`. Before a write allocates a sector, when the next sequence number lies
   more than `W` above the sequence of the newest anchor, the write closes the store and returns
   `FLASH_ERROR` with no flash call. So a session uses at most `W` sequence numbers after its newest
   anchor, and the walk from that anchor (recovery 2) reaches every sector numbered after it.
   Every committed snapshot is anchored before it is acknowledged, and without a failing sector a
   write numbers at most `L` sectors after the newest anchor, so only sectors that failed in the
   session use the span up (write protocol 7). The snapshot of `open` does not check the span, since
   its numbers start above it (recovery 7).

## Recovery (open)

1. **Anchor slots.** Every slot of both anchor sectors is read and classified. The newest valid anchor
   and the previous valid anchor are kept. A torn slot counts as used and is otherwise ignored. With no
   valid anchor, the open runs the full scan of point 4.
2. **Walk from the newest anchor.** The walk starts at the sector that the newest anchor names, sector
   `i` with sequence `a`. Sector `i` must hold a valid snapshot header with sequence `a` or `a + 1`.
   The next sectors are read in cyclic index order; each joins when its sequence number is one more than
   the previous sector's and at most `a + W`. The walk stops at the first sector that does not join, and
   after the sector numbered `a + W` or `2^32 - 1`, so it reads at most `W + 1` headers. The sectors
   that join are read as in point 5.
3. **Walk from the previous anchor.** When the walk of point 2 reads no acknowledged snapshot, the walk
   starts from the previous valid anchor, as point 2 does.
4. **Full scan.** When point 1 found no valid anchor, or when neither walk reads an acknowledged
   snapshot and neither anchor is the initial anchor, the open reads every sector header. A walk from
   the initial anchor, sequence `0`, that reads no acknowledged snapshot gives the empty store without
   a scan. The valid sectors are ordered by sequence number; the
   sector index breaks ties. The newest acknowledged snapshot starts the chain, and the chain joins
   sectors whose sequence numbers continue by one. The chain ends at the first sequence gap, at a
   snapshot sector and after a sector that ends in a torn record.
5. **Reading and applying.** A record is read at its exact size, so every byte of a record is read
   once. Reading a sector stops at an empty slot, at the end of the sector, or at the first torn record.
   The acknowledged transactions of the chain are applied to RAM in sequence order, and in record order
   within a sector. Verified bytes are copied into RAM; flash is not read again.
6. **Acknowledgement.** A transaction is acknowledged when its COMMIT is read and the count in the COMMIT
   equals the number of OPERATIONS records of that transaction read so far. A record of another
   transaction, a SEAL, or the end of the sector discards the records read without a COMMIT. While the
   search of point 4 tests a snapshot sector, its entries are applied to the entry table as they
   are read. When the first COMMIT of that sector does not match, or the sector ends before one, the
   entry table is cleared and the search goes on with the next older snapshot sector.
7. **Numbering.** An open that walks from an anchor numbers the next sequence number as the newest
   anchor's sequence plus `W + 1`. A full scan numbers it as the largest valid header sequence plus one. The next
   transaction number is one more than the largest transaction number of the records read.
8. Garbage sectors count as free and are erased before use. With no valid sector, the store opens empty.
9. `open` returns `CAPACITY` and leaves the store closed when a chain transaction holds more entries
   than `FKV_MAX_TRANSACTION_OPERATIONS`, or when the recovered state holds more than
   `FKV_MAX_KEYS` keys. The engine's own writes never produce either.
10. Recovery itself only reads. What `open` writes after it is described in the next section.
11. Each anchor slot is read once. A walk reads at most `W + 1` headers, and each sector that joins
    it once, so an open that walks from both anchors reads at most `2·(W + 1)` data sectors, whatever
    the sector count. A full scan reads every data sector once from its first record slot to its end,
    whatever the flash holds. `fkv_worst_case_cost` gives both bounds in calls and bytes: `open` for an
    open that recovers by a walk, and `open_any_content` for any flash content.

The walk reads only sectors that have not been allocated again since the anchor. Allocation takes
sectors in cyclic order, and the span keeps the sequence numbers of the sectors written after an
anchor within `W` of it (anchors 4), so the cap of point 2 leaves none of them out; the chain limit of "Geometry validation" keeps the data pool larger than `2L`.

## Durable decision on open

The last COMMIT of the chain may hold unstable bits, and two opens can read such a COMMIT
differently. `open` therefore records its reading on cleanly programmed flash before it returns:

1. `open` writes a snapshot of the recovered state into a newly allocated sector (write protocol 3
   and 4), appends its anchor, and returns only after the COMMIT is written and the anchor reads
   back. The snapshot's sector is then the whole live chain, and the session has started: the next
   write appends to that sector, and `close` seals it. An empty store gets a snapshot with no
   OPERATIONS record.
2. The snapshot's sequence number is the newest anchor's sequence plus `W + 1` (recovery 7), above
   every number that the span allowed since that anchor. The anchor of the snapshot names it, so the
   walk of the next open starts at it.
3. The snapshot needs a sequence number and a transaction number. When either counter is used up,
   `open` writes nothing and the session does not start: every write then returns `NO_SPACE` before
   any program or erase call, and `close` writes nothing, so the flash stays as `open` found it. When
   no sector is free, `open` returns `NO_SPACE` and the store stays closed.
4. A sector that fails while the snapshot is written is handled as in point 7 of the write protocol.
   When no sector is left, or the anchor of the snapshot fails, `open` returns `FLASH_ERROR` and the
   store stays closed.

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
- a full snapshot (header, the OPERATIONS records of `FKV_MAX_KEYS` largest entries, and a COMMIT) and
  the largest transaction (the OPERATIONS records of `FKV_MAX_TRANSACTION_OPERATIONS` largest entries,
  and a COMMIT) each fit in one sector together with the sector header. With the default capacities
  the full snapshot takes 4 records of 684 bytes, so it fits in 2768 bytes with the header and
  COMMIT. The two need not fit in one sector together: when they do not, a transaction that does not
  fit after the session's snapshot goes into a new sector;
- the chain limit is not below the reserve: the chain limit is computed on the data pool of `N - 2`
  sectors (write protocol 8), so a geometry with a reserve of 1 needs at least 5 sectors, and one with a
  reserve of 2 at least 7.

The chain limit is at most half the data pool, rounded up, minus 1, so the data pool is always more than
twice the chain limit. The walk of "Recovery" point 2 relies on that.

With the default capacities, 4096-byte sectors are accepted from 5 to 64 sectors, and 2768-byte sectors,
which need a reserve of 2, from 7 to 64. Fewer sectors are refused, since their chain limit is below the
reserve, and 65 sectors are refused, since they are above `FKV_MAX_SECTORS`.

The engine reads byte ranges at any offset, without alignment to a read unit. The `flashsim` port
(`flashkv_port_from_device`) therefore refuses a device whose read unit is not one byte.

## Time-series store

The time-series store is a separate store with its own flash port and geometry, so it never shares a
sector with the key-value store. It uses the checksum and the byte order of this document. Its sectors
are used in cyclic order. This section specifies the layout, the append, the open and the read.

### Sector header (16 bytes)

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 4 | magic | `46 4B 53 31` (`FKS1`) |
| 4 | 1 | format version | `1` |
| 5 | 1 | flags | `0` |
| 6 | 2 | padding | `00 00` |
| 8 | 4 | sector sequence number | at least 1 |
| 12 | 4 | header CRC32C | over bytes 0 to 11 |

A sector header is erased when all 16 bytes are `0xFF`. It is valid when the magic, the version, the
padding, the flags, the sequence number and the CRC all match, and garbage otherwise.

### Record (18-byte header, then the data)

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 4 | sequence number | at least 1 |
| 4 | 8 | timestamp | milliseconds, unsigned |
| 12 | 2 | data length | 0 to 64 |
| 14 | 4 | record CRC32C | over bytes 0 to 13, then the data |
| 18 | data length | data | the record's data |

Every slot of a series has the same size: the largest record, the 18 bytes before the data and 64
bytes of data, rounded up to the program unit. A shorter record leaves the rest of its slot, and the
padding is passed to the program call as `0xFF`. With a program unit of 1 byte and 64 bytes of data, a slot is 82 bytes. A 4096-byte sector holds
49 slots after its 16-byte header. A store of N sectors keeps at least (N − 1) × 49 slots, which is 735
for 16 sectors. The slots are counted by the rules of the open below.

### Append

1. A record takes the next slot of the active sector. Its timestamp must not be below the timestamp of
   the newest record; otherwise the append returns `OUT_OF_ORDER` and writes nothing. Equal timestamps
   are accepted.
2. When the active sector has no free slot, the next sector of the ring becomes the active sector. Every
   sector start erases the active sector first, then programs its header with the next sector sequence
   number. The header is programmed before any record of the sector. This applies to the first sector of
   a fresh store too, so a header program never lands on bits that an earlier torn program left.

### Open

1. Every sector header is read. A sector whose header is neither erased nor valid is erased. The active
   sector is the valid sector with the largest sector sequence number.
2. Every slot of every valid sector is read once. A slot whose bytes are all `0xFF` is empty. A slot that
   parses as a record is valid. Any other slot is torn and counts as used. The newest valid record of the
   store gives the next sequence number and the newest timestamp.
3. Let L be the last non-empty slot of the active sector. Slot L is a copy that an earlier open wrote
   when it is valid and the newest valid record before it in the active sector holds the same sequence
   number; torn slots between the two are skipped. When L is slot 0, the newest valid record of the
   sector before the active one is compared instead. For a copy, the open writes nothing, and the next
   append goes to slot L + 2, so slot L + 1 is skipped. Every open of the same flash decides the same
   way, so opens with no append between them read the same records.
   With no non-empty slot in a valid active sector, the open erases that sector and programs its header
   again with the same sequence number, and the next append goes to slot 0. An open that finds no valid
   sector writes nothing.
4. Otherwise, the next append goes to slot L + 2, so slot L + 1 is skipped. When slot L is valid, its
   record is copied, with its sequence number and timestamp, into slot L + 2 before the open returns.
   The next append then goes to slot L + 3. A reader counts the records of one sequence number once.
5. When the active sector has no slot for the skipped slot, or for the copy of a valid slot L, the open
   starts the next sector first, as an append does. The copy of a valid slot L then goes into slot 0 of
   that sector.

### Slots and the guarantee

A ring of N sectors of S slots keeps the records of its newest N − 1 sectors, which is at least
(N − 1) × S slots. An append uses one slot. An open after an append uses two slots: the skipped slot
and the copy. An open after an open uses at most one slot, the skipped slot before the next append, and
writes no copy. An open of an empty valid active sector erases it and writes its header instead of a
slot. A copy is not a new record, so a reader returns each record once.

### Read

1. A reader keeps a cursor: the sector sequence number and the slot where the next read starts, and the
   sequence number of the last record it returned. A cursor of zeros starts at the oldest record.
2. A read returns the first record after the cursor, in sequence order, whose timestamp is at least the
   retention cutoff that the caller passes. The read does not read the clock. Sectors are read in
   ascending sector sequence order, and a record whose sequence number is at or below the last returned
   one is skipped, so a copy is returned once.
3. The cursor moves only when a record is returned. A read that finds no record leaves it where it was,
   so a record appended later is returned by the next read.
4. A record whose data does not fit the caller's buffer is not consumed: the read returns
   `BUFFER_TOO_SMALL` and the cursor stays where it was.

### Power cuts

A power cut stops one operation. The sweep in `tests/engine/test_series_power_cut.c` runs a workload of
50 appends in five groups, each group opening the series again. It cuts power at every operation of that
workload, in four ways: a clean cut that leaves the operation unstarted, a clean cut that completes it,
a torn program with unstable bits, and a torn erase. After each cut it opens, reads, opens again and
reads again. It checks that:

1. the two reads return the same records;
2. the records follow in sequence order, each with the timestamp and the data of its append, and the
   timestamps are consecutive;
3. every acknowledged record of the newest N − 1 sectors is read, and the last record is the newest
   acknowledged record or the record in flight.

A cut tears at most one of a record and its copy. A copy is written by an open after its record is
complete, and one operation stops at a cut. A cut that tears the copy leaves the record complete, and a
cut before the copy is written leaves no copy. A reader returns a record once, so one complete copy is
enough.

A sector header can read as valid at one open and as torn at a later open, because each read draws its
unstable bits again. So a record must not sit under a header whose program a cut may have torn. An open
that finds a valid active sector with no record erases that sector and programs its header again before
any record goes into it, so every record sits under a header whose program returned OK. The same erase
clears the unstable bits that a torn first record left in slot 0, so the next append uses slot 0. The
cost is one erase and one header program, at an open that finds an empty valid active sector. The wear
cost is not bounded by appends: a store opened again and again without an append erases that same
sector at every open, because the sector stays empty.

The sweep makes one cut in each run: a second power cut during the recovery is not checked.
