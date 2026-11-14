#ifndef LEVELX_KV_SCAN_TARGET_H
#define LEVELX_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs the LevelX NOR flash manager on the simulated flash of the
 * adapter. Its store names the logical sector of a four-byte campaign key by the key's low 29
 * bits, the bits that LevelX keeps. The returned object is static and never changes. */
const struct scan_target *levelx_scan_target(void);

#endif
