#ifndef ESP_IDF_NVS_KV_SCAN_TARGET_H
#define ESP_IDF_NVS_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs ESP-IDF NVS on the simulated flash of the adapter. The target's
 * store is the adapter's store, so each four-byte campaign key is stored under its hexadecimal
 * name. The returned object is static and never changes. */
const struct scan_target *esp_idf_nvs_scan_target(void);

#endif
