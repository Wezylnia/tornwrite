#ifndef SCAN_TARGET_H
#define SCAN_TARGET_H

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <scan/scan.h>

/* Describes one storage library to the power-cut scanner. The scanner builds the simulated flash
 * from `flash_geometry` and drives the library only through the operations below. */
struct scan_target {
    /* Identifier written to every record, such as "littlefs". Lower case, NUL-terminated. */
    const char *name;
    /* Simulated flash that the library runs on. */
    struct fsim_geometry flash_geometry;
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
};

#endif
