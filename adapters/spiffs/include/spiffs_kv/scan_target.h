#ifndef SPIFFS_KV_SCAN_TARGET_H
#define SPIFFS_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs the SPIFFS key-value store on the simulated flash of the
 * adapter. The returned object is static and never changes. */
const struct scan_target *spiffs_scan_target(void);

#endif
