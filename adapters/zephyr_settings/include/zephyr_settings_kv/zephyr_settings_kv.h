#ifndef ZEPHYR_SETTINGS_KV_ZEPHYR_SETTINGS_KV_H
#define ZEPHYR_SETTINGS_KV_ZEPHYR_SETTINGS_KV_H

#include <stdbool.h>
#include <stddef.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

#if defined(__GNUC__) || defined(__clang__)
#define ZEPHYR_SETTINGS_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define ZEPHYR_SETTINGS_KV_WARN_UNUSED_RESULT
#endif

/* Every key is four bytes. The settings subsystem names the entry of a key "kv/" followed by the
 * eight lowercase hex digits of the key bytes, in byte order. */
#define ZEPHYR_SETTINGS_KV_KEY_BYTES 4U

/* The longest value the store accepts: the value bound of the settings subsystem,
 * SETTINGS_MAX_VAL_LEN. */
#define ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES 256U

/* Result of a Zephyr settings adapter call. */
enum zephyr_settings_kv_status {
    ZEPHYR_SETTINGS_KV_STATUS_OK = 0,
    ZEPHYR_SETTINGS_KV_STATUS_INVALID_ARGUMENT = -1,
    ZEPHYR_SETTINGS_KV_STATUS_NO_MEMORY = -2,
    ZEPHYR_SETTINGS_KV_STATUS_LIBRARY_ERROR = -3,
    ZEPHYR_SETTINGS_KV_STATUS_BUSY = -4,
    ZEPHYR_SETTINGS_KV_STATUS_READ_BUDGET_EXCEEDED = -5
};

struct zephyr_settings_kv;

/* Creates an adapter that runs the Zephyr settings subsystem with its FCB backend on `device`, one
 * FCB sector per flash sector. The subsystem keeps its store in process globals, so only one
 * adapter is live at a time. Returns INVALID_ARGUMENT for a NULL argument, a geometry that cannot
 * be read, a read unit that is not one byte, or more sectors than FCB's 16-bit count holds; BUSY
 * while another adapter is live; and NO_MEMORY. `adapter_out` is cleared on failure. The caller
 * owns the device and keeps it alive until the adapter is destroyed. */
ZEPHYR_SETTINGS_KV_WARN_UNUSED_RESULT enum zephyr_settings_kv_status
zephyr_settings_kv_create(struct fsim_device *device, struct zephyr_settings_kv **adapter_out);

/* Erases every sector and mounts the store on the erased flash. Returns INVALID_ARGUMENT for a NULL
 * adapter, LIBRARY_ERROR when an erase or the mount fails, and NO_MEMORY when the loaded copy
 * cannot grow. */
ZEPHYR_SETTINGS_KV_WARN_UNUSED_RESULT enum zephyr_settings_kv_status
zephyr_settings_kv_format(struct zephyr_settings_kv *adapter);

/* Mounts the store on the flash as it is, and loads its live keys into the adapter's copy with one
 * settings_load_subtree_direct call. The store's calls then answer from the copy. Returns
 * INVALID_ARGUMENT for a NULL adapter, LIBRARY_ERROR when the backend refuses the flash or a power
 * cut interrupts the load, NO_MEMORY when the copy cannot grow, and READ_BUDGET_EXCEEDED when the
 * load runs out of its read budget, so that the library does not return; the stop is then kept for
 * zephyr_settings_kv_last_read_stall. A mount that fails leaves the store refusing its calls with
 * IO_ERROR. */
ZEPHYR_SETTINGS_KV_WARN_UNUSED_RESULT enum zephyr_settings_kv_status
zephyr_settings_kv_mount(struct zephyr_settings_kv *adapter);

/* The stop of a library call that ran out of its read budget: the budget in reads of one call, and
 * the read that exceeded it, with its address and length in bytes. */
struct zephyr_settings_kv_read_stall {
    size_t budget_reads;
    size_t address_bytes;
    size_t length_bytes;
};

/* Stores in `stall_out` the stop of the last library call of `adapter`, when that call ran out of
 * its read budget, and returns true. Returns false, and leaves `stall_out` unchanged, for a NULL
 * argument and for a last call that did not run out. */
bool zephyr_settings_kv_last_read_stall(const struct zephyr_settings_kv *adapter,
                                        struct zephyr_settings_kv_read_stall *stall_out);

/* Releases the adapter and its binding. Accepts NULL. Never owns the device. */
void zephyr_settings_kv_destroy(struct zephyr_settings_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. Before the first successful mount, `put`,
 * `get` and `remove` return IO_ERROR. `put` refuses an empty value, because the backend stores an
 * empty value as a deletion record, and a value longer than ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES with
 * INVALID_ARGUMENT. It writes through the library and updates the copy only when the write
 * succeeds: a full flash is NO_SPACE, a power cut is IO_ERROR, and a copy that cannot grow is
 * NO_MEMORY. `get` answers from the copy and runs no flash operation: it reports NOT_FOUND for an
 * absent key and BUFFER_TOO_SMALL for a value that does not fit, which leaves the output unchanged.
 * `remove` answers NOT_FOUND from the copy for an absent key, without writing. A present key is
 * deleted through the library, and the copy drops it only when the deletion succeeds. `sync`
 * returns at once: the backend writes each entry before its call returns. `reopen` clears a power
 * cut on the device and mounts the store again, which reloads the copy from the flash. Until that
 * reopen, a power cut leaves the copy as the last successful call left it. Over a NULL adapter
 * every callback returns INVALID_ARGUMENT. The returned store does not own the adapter. */
struct kv_store zephyr_settings_kv_as_store(struct zephyr_settings_kv *adapter);

#endif
