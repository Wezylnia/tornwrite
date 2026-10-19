#ifndef LITTLEFS_KV_SCAN_TARGET_H
#define LITTLEFS_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs LittleFS on an 8 x 256-byte simulated flash with 16-byte read
 * and program units. The returned object is static and never changes. */
const struct scan_target *lfs_kv_scan_target(void);

#endif
