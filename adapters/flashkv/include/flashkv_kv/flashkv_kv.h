#ifndef FLASHKV_KV_FLASHKV_KV_H
#define FLASHKV_KV_FLASHKV_KV_H

#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

struct flashkv_kv;

/* Creates an adapter that runs the flashkv engine on `device` through its flash port. The device
 * must read single bytes. Returns INVALID_ARGUMENT for a NULL argument or a device the port
 * refuses, and NO_MEMORY; `adapter_out` is cleared on failure. The caller owns the device and keeps
 * it alive until the adapter is destroyed. */
FLASHKV_KV_WARN_UNUSED_RESULT enum flashkv_kv_status
flashkv_kv_create(struct fsim_device *device, struct flashkv_kv **adapter_out);

/* Erases every sector and opens an empty store (`fkv_format`). Returns INVALID_ARGUMENT for a NULL
 * adapter and ENGINE_ERROR when the engine refuses the geometry or an erase fails. */
FLASHKV_KV_WARN_UNUSED_RESULT enum flashkv_kv_status flashkv_kv_format(struct flashkv_kv *adapter);

/* Opens the store already on the flash (`fkv_open`), which may write a snapshot. Returns
 * INVALID_ARGUMENT for a NULL adapter and ENGINE_ERROR when the engine cannot open the store. */
FLASHKV_KV_WARN_UNUSED_RESULT enum flashkv_kv_status flashkv_kv_mount(struct flashkv_kv *adapter);

/* Releases the adapter without closing the store, so no seal is written and the flash is not
 * touched, as after a power cut. Accepts NULL. Never owns the device. */
void flashkv_kv_destroy(struct flashkv_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. Engine results map to the common
 * statuses: a key beyond the engine's key limit and a full flash are NO_SPACE, a failed flash
 * operation and a store left closed by one are IO_ERROR. `sync` returns at once, because every
 * engine write completes before its call returns. `reopen` clears a power cut on the device and
 * opens the store again without closing it. The returned store does not own the adapter. Over a
 * NULL adapter every callback returns INVALID_ARGUMENT.
 *
 * The store's maintenance table maps the engine's transactions and snapshots and has no collect,
 * because the engine compacts inside a write. A transaction call in the wrong state is
 * INVALID_ARGUMENT, and an operation that the transaction cannot hold, or a commit that would take
 * the store beyond its key limit, is NO_SPACE; after that commit the transaction stays open. The
 * adapter holds one snapshot, a copy of the engine's entries, which `reopen`, `flashkv_kv_mount`
 * and `flashkv_kv_format` discard. */
struct kv_store flashkv_kv_as_store(struct flashkv_kv *adapter);

#endif
