#ifndef ZMS_KV_COMPAT_ZEPHYR_TOOLCHAIN_H
#define ZMS_KV_COMPAT_ZEPHYR_TOOLCHAIN_H

/* The attributes and the compile-time assertion of Zephyr toolchain.h that ZMS and its CRC source
 * use, for GCC and Clang. */

#define __packed __attribute__((__packed__))
#define __weak   __attribute__((__weak__))

#define BUILD_ASSERT(expression, message) _Static_assert(expression, message)

/* ZMS marks the functions that its unit tests call with this; in this build they stay static. */
#define ZTESTABLE_STATIC static

#endif
