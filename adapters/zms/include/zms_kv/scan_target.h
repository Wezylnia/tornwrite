#ifndef ZMS_KV_SCAN_TARGET_H
#define ZMS_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs Zephyr ZMS on the simulated flash of the adapter, named "zms".
 * It supports one flash layout: 16 sectors of 4096 bytes, read and programmed one byte at a time.
 * Its store is the adapter's store: a four-byte key is the 32-bit ZMS id, read as a little-endian
 * number, and the reserved id 0xFFFFFFFF is refused with INVALID_ARGUMENT. `create` returns
 * DEVICE_ERROR, with its output unchanged, when the adapter refuses the device or cannot be
 * allocated; `format_and_mount` and `mount` return DEVICE_ERROR when a flash operation or the ZMS
 * mount fails. The returned object is static, never changes and is never freed. */
const struct scan_target *zms_scan_target(void);

#endif
