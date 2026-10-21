#ifndef FLASHKV_KV_SCAN_TARGET_H
#define FLASHKV_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs the flashkv engine on the campaign's simulated flash. It
 * supports only the comparison geometry: 16 sectors of 4096 bytes, read and programmed one byte at
 * a time. The returned object is static and never changes. */
const struct scan_target *flashkv_scan_target(void);

#endif
