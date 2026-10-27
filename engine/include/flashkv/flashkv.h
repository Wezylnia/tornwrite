#ifndef FLASHKV_FLASHKV_H
#define FLASHKV_FLASHKV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flashkv/config.h"
#include "flashkv/flash_port.h"
#include "flashkv/lock_port.h"
#include "flashkv/status.h"

/* Every call below except fkv_format and fkv_open returns NOT_OPEN on a store that is not open. A
 * sector whose erase or program fails while the engine writes is marked failed for the rest of the
 * session, and the write is redone in another sector, after a compaction when a record failed. When
 * no sector is left, or when the failed sectors use up the sequence numbers within the span of the
 * newest anchor, the call returns FLASH_ERROR and closes the store, so later calls return NOT_OPEN
 * until the store is opened again. A failing read during fkv_open, and a failing erase
 * during fkv_format, return FLASH_ERROR.
 *
 * One task, the writer, calls the functions that change a store: fkv_format, fkv_open,
 * fkv_open_shared, fkv_put, fkv_delete, the transaction functions and fkv_close. The engine does
 * not detect a second writer. Other tasks may call fkv_get, fkv_snapshot_take and the iterator
 * functions on a store opened with fkv_open_shared while the writer works; on a store opened
 * otherwise, only the writer calls them. A reader sees the entries before or after each
 * acknowledged write, never a part of one. A snapshot belongs to the task that took it, which reads
 * it without the store's lock. */

/* A live key and its value, held in RAM. The store keeps its entries sorted by key bytes. */
struct fkv_entry {
    uint8_t key_length;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint16_t value_length;
    uint8_t value[FKV_MAX_VALUE_BYTES];
};

/* The entries of a store, held in RAM sorted by key bytes, and their number. */
struct fkv_entry_table {
    size_t entry_count;
    struct fkv_entry entries[FKV_MAX_KEYS];
};

/* An operation of the open transaction. Its key and value are copied when it is queued. */
struct fkv_operation {
    bool is_delete;
    uint8_t key_length;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint16_t value_length;
    uint8_t value[FKV_MAX_VALUE_BYTES];
};

/* The store. The caller allocates it; the engine alone reads and writes its fields. A store filled
 * with zero bytes is closed. */
struct fkv_store {
    struct fkv_flash_port port;
    /* The lock of fkv_open_shared, or a zero port for a store that has none. */
    struct fkv_lock_port lock;
    bool open;
    struct fkv_entry_table table;
    bool sector_in_chain[FKV_MAX_SECTORS];
    bool sector_failed[FKV_MAX_SECTORS];
    size_t active_sector;
    size_t active_offset_bytes;
    uint32_t active_sequence;
    size_t last_allocated_sector;
    bool session_started;
    uint32_t next_sequence;
    uint32_t next_transaction;
    bool last_record_is_seal;
    bool transaction_open;
    size_t operation_count;
    struct fkv_operation operations[FKV_MAX_TRANSACTION_OPERATIONS];
    /* The anchor log position, and the newest committed snapshot, which the next anchor names. */
    size_t anchor_sector;
    size_t anchor_slots_used;
    uint32_t anchored_sequence;
    bool newest_anchor_in_active;
    bool snapshot_known;
    size_t snapshot_sector;
    uint32_t snapshot_sequence;
};

/* The flash work of one engine call: erase calls, program calls and the bytes they program, and
 * read calls and the bytes they read. */
struct fkv_operation_cost {
    size_t erase_count;
    size_t program_count;
    size_t program_bytes;
    size_t read_count;
    size_t read_bytes;
};

/* The most flash work of each call on one geometry. write covers fkv_put, fkv_delete and
 * fkv_transaction_commit. open covers an open that recovers by a walk from an anchor, as an open of
 * flash that the engine wrote does; open_any_content covers an open on any flash content, which may
 * also read every data sector. */
struct fkv_worst_case {
    struct fkv_operation_cost write;
    struct fkv_operation_cost close;
    struct fkv_operation_cost open;
    struct fkv_operation_cost open_any_content;
};

/* Computes the most flash work that one write, one close and one open do on the geometry of port
 * when no flash call fails. Each sector that fails during a call adds at most the write cost to
 * that call. The open's reads depend only on the geometry: a walk reads at most the sequence span
 * plus one sectors, and a full scan each data sector once. The open's cost includes the anchor
 * sector switch and the second anchor program that follow an anchor that does not read back. The
 * functions of port are not called. Returns INVALID_ARGUMENT, leaving cost_out unchanged, for a
 * NULL argument or a geometry that fkv_format refuses. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_worst_case_cost(const struct fkv_flash_port *port,
                                                           struct fkv_worst_case *cost_out);

/* Erases every sector of the flash behind port and opens an empty store on it. Returns
 * INVALID_ARGUMENT for a NULL argument or a geometry the engine does not accept, and FLASH_ERROR
 * when an erase fails; the store is then closed. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_format(struct fkv_store *store,
                                                  const struct fkv_flash_port *port);

/* Opens the store on the flash behind port and recovers its acknowledged state: a transaction is
 * applied when its commit was read, and not otherwise. Flash with no valid sector header opens as
 * an empty store. Then writes a snapshot of the recovered state into a free sector and anchors it
 * before returning, so that the next open walks from that snapshot and finds the same content; the
 * session has then started. When the sequence or the transaction numbers are used up, the open
 * writes nothing, and every write of the session returns NO_SPACE. Returns FLASH_ERROR when a read
 * fails, when no sector is left for the snapshot after a failure, or when its anchor fails;
 * NO_SPACE when the snapshot finds no free sector; or CAPACITY when the state holds more than
 * FKV_MAX_KEYS keys; and leaves the store closed. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_open(struct fkv_store *store,
                                                const struct fkv_flash_port *port);

/* Opens the store as fkv_open does, for readers in other tasks. The store keeps a copy of lock and
 * holds it only while it changes its entries or its open flag, never during a flash call; fkv_get,
 * fkv_snapshot_take and the iterator functions hold it while they read the entries. The lock must
 * outlive the session. Returns INVALID_ARGUMENT, leaving the store unchanged, for a NULL lock or a
 * lock without both functions; otherwise returns what fkv_open returns. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_open_shared(struct fkv_store *store,
                                                       const struct fkv_flash_port *port,
                                                       const struct fkv_lock_port *lock);

/* Copies the value of key into value and sets length_out to its length. Returns INVALID_ARGUMENT
 * for a NULL store, key or length_out, a key_length outside 1 to FKV_MAX_KEY_BYTES, or a NULL value
 * with a nonzero capacity. Returns NOT_FOUND when the key is absent, and BUFFER_TOO_SMALL with
 * length_out set, copying nothing, when capacity is below the value length. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_get(const struct fkv_store *store, const uint8_t *key,
                                               size_t key_length, uint8_t *value, size_t capacity,
                                               size_t *length_out);

/* A copy of the entries of a store, which fkv_snapshot_take fills. The caller allocates it; the
 * engine alone reads and writes its fields. It holds up to FKV_MAX_KEYS entries, so its size is
 * fixed at compile time, and later writes and the close of the store leave it unchanged. A snapshot
 * filled with zero bytes holds no key. */
struct fkv_snapshot {
    struct fkv_entry_table table;
};

/* Copies the entries of store into snapshot_out while it holds the store's lock, so that the copy
 * holds the entries before or after each acknowledged write. Returns INVALID_ARGUMENT for a NULL
 * argument and NOT_OPEN for a closed store; snapshot_out is then unchanged. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_snapshot_take(const struct fkv_store *store,
                                                         struct fkv_snapshot *snapshot_out);

/* Copies the value of key in snapshot into value and sets length_out to its length, as fkv_get
 * does in a store; it takes no lock. Returns INVALID_ARGUMENT for a NULL snapshot, key or
 * length_out, a key_length outside 1 to FKV_MAX_KEY_BYTES, a NULL value with a nonzero capacity, or
 * a snapshot whose entry count is above FKV_MAX_KEYS, and NOT_FOUND when the snapshot lacks the
 * key; length_out is then unchanged. Returns BUFFER_TOO_SMALL with length_out set, copying nothing,
 * when capacity is below the value length. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_snapshot_get(const struct fkv_snapshot *snapshot,
                                                        const uint8_t *key, size_t key_length,
                                                        uint8_t *value, size_t capacity,
                                                        size_t *length_out);

/* Stores value under key as one transaction. When the transaction needs a sector and the chain is
 * at its limit, the put first compacts the chain into a snapshot sector. Returns INVALID_ARGUMENT
 * for a NULL store or key, a key_length outside 1 to FKV_MAX_KEY_BYTES, a value_length above
 * FKV_MAX_VALUE_BYTES, or a NULL value with a nonzero length; TRANSACTION_STATE while a
 * transaction is open; CAPACITY, writing nothing, for a new key beyond FKV_MAX_KEYS; and NO_SPACE
 * when the sector or transaction numbers are used up. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_put(struct fkv_store *store, const uint8_t *key,
                                               size_t key_length, const uint8_t *value,
                                               size_t value_length);

/* Removes key as one transaction, compacting first as fkv_put does. Returns INVALID_ARGUMENT for a
 * NULL store or key or a key_length outside 1 to FKV_MAX_KEY_BYTES; TRANSACTION_STATE while a
 * transaction is open; NOT_FOUND, writing nothing, when the key is absent; and NO_SPACE when the
 * sector or transaction numbers are used up. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_delete(struct fkv_store *store, const uint8_t *key,
                                                  size_t key_length);

/* Opens a transaction. Returns INVALID_ARGUMENT for a NULL store and TRANSACTION_STATE when one is
 * already open. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_transaction_begin(struct fkv_store *store);

/* Queues a put in the open transaction; nothing is written before the commit. Returns
 * INVALID_ARGUMENT for the arguments that fkv_put refuses, TRANSACTION_STATE when no transaction is
 * open, and CAPACITY when the transaction already holds FKV_MAX_TRANSACTION_OPERATIONS operations.
 */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_transaction_put(struct fkv_store *store,
                                                           const uint8_t *key, size_t key_length,
                                                           const uint8_t *value,
                                                           size_t value_length);

/* Queues a delete in the open transaction. The key must be present at this point of the
 * transaction, counting the operations queued before it; otherwise returns NOT_FOUND. Returns
 * INVALID_ARGUMENT for the arguments that fkv_delete refuses, TRANSACTION_STATE when no transaction
 * is open, and CAPACITY when the transaction already holds FKV_MAX_TRANSACTION_OPERATIONS
 * operations. */
FKV_WARN_UNUSED_RESULT enum fkv_status
fkv_transaction_delete(struct fkv_store *store, const uint8_t *key, size_t key_length);

/* Writes the queued operations as one transaction, compacting first as fkv_put does, and applies
 * them to RAM in order. Returns INVALID_ARGUMENT for a NULL store, TRANSACTION_STATE when no
 * transaction is open, CAPACITY, writing nothing, when an operation would take the store above
 * FKV_MAX_KEYS keys, and NO_SPACE when the sector or transaction numbers are used up; after
 * CAPACITY and NO_SPACE the transaction stays open, so the caller may abort it. An empty
 * transaction writes nothing. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_transaction_commit(struct fkv_store *store);

/* Discards the queued operations and closes the transaction. Returns INVALID_ARGUMENT for a NULL
 * store and TRANSACTION_STATE when no transaction is open. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_transaction_abort(struct fkv_store *store);

/* An iteration over the live keys of a store or over the keys of a snapshot, held in caller memory.
 * It holds its bound and the last key it returned, not a position in the entries, so a write
 * between two steps neither skips nor repeats a key that stays live. The engine alone reads and
 * writes its fields. */
struct fkv_iterator {
    /* The store whose entries the iteration reads, or NULL for an iteration over a snapshot. */
    const struct fkv_store *store;
    /* The entries that the iteration reads: those of the store or those of the snapshot. */
    const struct fkv_entry_table *table;
    bool by_prefix;
    uint8_t bound_length;
    uint8_t bound[FKV_MAX_KEY_BYTES];
    bool after_from;
    uint8_t from_length;
    uint8_t from[FKV_MAX_KEY_BYTES];
};

/* Starts an iteration over the keys that begin with prefix, in ascending byte order with a shorter
 * key before a longer one that it begins. A prefix_length of 0 visits every key, and prefix may
 * then be NULL. Returns INVALID_ARGUMENT for a NULL store or iterator, a prefix_length above
 * FKV_MAX_KEY_BYTES, or a NULL prefix with a nonzero length, and NOT_OPEN for a closed store; the
 * iterator is then unchanged. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_iterator_begin_prefix(const struct fkv_store *store,
                                                                 const uint8_t *prefix,
                                                                 size_t prefix_length,
                                                                 struct fkv_iterator *iterator);

/* Starts an iteration over the keys k with start <= k < end, in the order of
 * fkv_iterator_begin_prefix. A start_length of 0 starts at the first key and an end_length of 0
 * leaves the end open; the bound may then be NULL. A range whose start is not below its end is
 * empty. Returns INVALID_ARGUMENT for a NULL store or iterator, a bound longer than
 * FKV_MAX_KEY_BYTES, or a NULL bound with a nonzero length, and NOT_OPEN for a closed store; the
 * iterator is then unchanged. */
FKV_WARN_UNUSED_RESULT enum fkv_status
fkv_iterator_begin_range(const struct fkv_store *store, const uint8_t *start, size_t start_length,
                         const uint8_t *end, size_t end_length, struct fkv_iterator *iterator);

/* Starts an iteration over the keys of snapshot that begin with prefix, as
 * fkv_iterator_begin_prefix does over a store. Returns INVALID_ARGUMENT for a NULL snapshot or
 * iterator, a snapshot whose entry count is above FKV_MAX_KEYS, or a prefix that
 * fkv_iterator_begin_prefix refuses; the iterator is then unchanged. The snapshot must outlive the
 * iteration. */
FKV_WARN_UNUSED_RESULT enum fkv_status
fkv_snapshot_iterator_begin_prefix(const struct fkv_snapshot *snapshot, const uint8_t *prefix,
                                   size_t prefix_length, struct fkv_iterator *iterator);

/* Starts an iteration over the keys k of snapshot with start <= k < end, as
 * fkv_iterator_begin_range does over a store. Returns INVALID_ARGUMENT for a NULL snapshot or
 * iterator, a snapshot whose entry count is above FKV_MAX_KEYS, or a bound that
 * fkv_iterator_begin_range refuses; the iterator is then unchanged. The snapshot must outlive the
 * iteration. */
FKV_WARN_UNUSED_RESULT enum fkv_status
fkv_snapshot_iterator_begin_range(const struct fkv_snapshot *snapshot, const uint8_t *start,
                                  size_t start_length, const uint8_t *end, size_t end_length,
                                  struct fkv_iterator *iterator);

/* Copies the first live key after the last one returned, or from the start when none was returned,
 * that lies within the bound, with its value, and advances past it. Sets key_length_out and
 * value_length_out. Returns NOT_FOUND, without advancing, when no such key is live; a later call
 * returns a key added since. Returns BUFFER_TOO_SMALL with both lengths set, copying nothing and
 * without advancing, when key_capacity or value_capacity is below the length. Returns
 * INVALID_ARGUMENT for a NULL iterator or length output, an iterator that no begin function
 * started, or a NULL key or value with a nonzero capacity, and NOT_OPEN when the store of the
 * iterator is closed. A step over a snapshot takes no lock. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_iterator_next(struct fkv_iterator *iterator,
                                                         uint8_t *key, size_t key_capacity,
                                                         size_t *key_length_out, uint8_t *value,
                                                         size_t value_capacity,
                                                         size_t *value_length_out);

/* Closes the store. The first close of a session writes a seal after the last record, unless the
 * last record already is one; a seal that needs a sector when the chain is at its limit compacts
 * first. Returns TRANSACTION_STATE while a transaction is open. When that compaction finds no
 * transaction number left, or the sector numbers are used up, returns NO_SPACE and the store stays
 * open. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_close(struct fkv_store *store);

#endif
