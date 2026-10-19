#ifndef FLASHDB_KV_SCAN_TARGET_H
#define FLASHDB_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs the FlashDB key-value database on the fixed simulated flash of
 * the adapter. The returned object is static and never changes. */
const struct scan_target *flashdb_scan_target(void);

#endif
