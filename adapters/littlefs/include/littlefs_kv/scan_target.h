#ifndef LITTLEFS_KV_SCAN_TARGET_H
#define LITTLEFS_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs LittleFS on the campaign's simulated flash. The returned object
 * is static and never changes. */
const struct scan_target *littlefs_scan_target(void);

#endif
