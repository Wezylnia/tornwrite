#ifndef SCAN_TARGET_H
#define SCAN_TARGET_H

#include <stdbool.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <scan/scan.h>

/* A preload plan that a target knows in advance: the filler put count of the plain preload's erase
 * plan for one workload seed, on the geometry that the target supports. */
struct scan_known_preload {
    uint64_t workload_seed;
    uint32_t filler_put_count;
};

/* The stop of a library call that ran out of its read budget: the budget in reads of one call, and
 * the address and the length in bytes of the read that exceeded it. */
struct scan_read_budget_stall {
    uint64_t budget_reads;
    uint64_t address_bytes;
    uint64_t length_bytes;
};

/* Describes one storage library to the power-cut scanner. The scanner builds the simulated flash
 * from the campaign's geometry and drives the library only through the operations below. */
struct scan_target {
    /* Identifier written to every record, such as "littlefs". Lower case, NUL-terminated. */
    const char *name;
    /* Returns true when the library can run on a flash with `geometry`. The campaign rejects any
     * other geometry before it touches the flash. */
    bool (*supports_geometry)(const struct fsim_geometry *geometry);
    /* Binds a new library instance to `device`. The device stays owned by the caller. Stores the
     * instance in `*adapter_out`. Returns DEVICE_ERROR when the library rejects the geometry. */
    enum scan_status (*create)(struct fsim_device *device, void **adapter_out);
    /* Releases an instance returned by `create`. Accepts NULL. */
    void (*destroy)(void *adapter);
    /* Formats the flash and mounts the empty library. */
    enum scan_status (*format_and_mount)(void *adapter);
    /* Mounts the existing image. */
    enum scan_status (*mount)(void *adapter);
    /* Returns the key-value view of an instance. */
    struct kv_store (*as_store)(void *adapter);
    /* The number of keys that the library's design holds, or 0 when it declares none. A store that
     * holds this many keys refuses a new key with NO_SPACE, and the write probe of a recovered
     * store that holds them may be refused for that reason. The campaigns excuse such a probe
     * refusal of a store that holds at least the threshold of its run. The threshold is the smaller
     * of this limit and the fewest live keys at which the run's uncut workload refused a put of a
     * new key or a delete, with at least one key live, and it is 0 when neither is known. */
    uint32_t key_limit;
    /* True when the library reaches its flash through a binding that one live instance holds, so a
     * second instance cannot be created while the first is alive. A target with a static binding
     * sets `suspend` and `resume` as well, when its library allows the binding to be released. */
    bool static_binding;
    /* Releases the binding of an instance that holds it, and keeps the instance whole: its library
     * state, its database and its device stay as they are, so another instance may use the binding
     * meanwhile. Returns INVALID_ARGUMENT for an instance that does not hold the binding. NULL when
     * the library does not release its binding. */
    enum scan_status (*suspend)(void *adapter);
    /* Binds an instance that `suspend` released, so that it is the one that holds the binding
     * again. Returns DEVICE_ERROR while another instance holds the binding. NULL when the library
     * does not release its binding. */
    enum scan_status (*resume)(void *adapter);
    /* Optional. When not NULL, scan_plan_preload returns this plan for a config with the seed that
     * it names and without resident keys, on a geometry that the target supports, instead of
     * measuring every count. NULL for a target without a known plan. */
    const struct scan_known_preload *known_preload;
    /* Optional. When not NULL, reports the stop of the last library call of `adapter` that ran out
     * of its read budget, and returns true; returns false for an instance without such a stop. NULL
     * for a target without a read budget. */
    bool (*read_budget_stall)(const void *adapter, struct scan_read_budget_stall *stall_out);
};

#endif
