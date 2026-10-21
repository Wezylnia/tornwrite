#ifndef ZEPHYR_NVS_KV_SCAN_TARGET_H
#define ZEPHYR_NVS_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs Zephyr NVS on the simulated flash of the adapter. The target's
 * store addresses each entry by the low sixteen bits of its four-byte key, the id NVS uses. The
 * returned object is static and never changes. */
const struct scan_target *zephyr_nvs_scan_target(void);

#endif
