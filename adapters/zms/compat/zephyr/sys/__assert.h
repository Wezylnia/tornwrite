#ifndef ZMS_KV_COMPAT_ZEPHYR_SYS_ASSERT_H
#define ZMS_KV_COMPAT_ZEPHYR_SYS_ASSERT_H

/* Zephyr assertion macros, mapped to the C library assert. Like Zephyr's own header, it brings in
 * the toolchain attributes. */

#include <assert.h>

#include <zephyr/toolchain.h>

#define __ASSERT_NO_MSG(test) assert(test)
#define __ASSERT(test, ...)   assert(test)

#endif
