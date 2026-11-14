#ifndef LITTLEFS_KV_SCAN_TARGET_H
#define LITTLEFS_KV_SCAN_TARGET_H

#include <scan/target.h>

/* Returns the scan target that runs LittleFS on the campaign's simulated flash. The returned object
 * is static and never changes. */
const struct scan_target *littlefs_scan_target(void);

/* The LittleFS scan target whose adapter writes each put in place (LFS_KV_PUT_IN_PLACE). */
const struct scan_target *littlefs_in_place_scan_target(void);

/* The LittleFS scan target whose adapter keeps the keys in the directory `values` and renames each
 * staging file into it (LFS_KV_PUT_CROSS_PAIR), so the rename of a put crosses two metadata pairs.
 */
const struct scan_target *littlefs_cross_pair_scan_target(void);

#endif
