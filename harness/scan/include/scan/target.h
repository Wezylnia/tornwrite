#ifndef SCAN_TARGET_H
#define SCAN_TARGET_H

#include <stdbool.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <scan/scan.h>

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
};

#endif
