#ifndef EASYFLASH_KV_SCAN_TARGET_H
#define EASYFLASH_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs the EasyFlash environment store for the power-cut scanner. The
 * target takes the one layout of easyflash_kv_supports_geometry, and it binds one instance at a
 * time. */
const struct scan_target *easyflash_scan_target(void);

#endif /* EASYFLASH_KV_SCAN_TARGET_H */
