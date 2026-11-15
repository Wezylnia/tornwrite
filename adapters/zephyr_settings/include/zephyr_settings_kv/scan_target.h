#ifndef ZEPHYR_SETTINGS_KV_SCAN_TARGET_H
#define ZEPHYR_SETTINGS_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs the Zephyr settings subsystem with its FCB backend on the
 * simulated flash of the adapter. The target takes one flash layout, 16 sectors of 4096 bytes with
 * one-byte program units, and its store is the key-value store of the adapter. The returned object
 * is static and never changes. */
const struct scan_target *zephyr_settings_scan_target(void);

#endif
