#ifndef ZEPHYR_SETTINGS_COMPAT_ZEPHYR_SYS_ASSERT_H
#define ZEPHYR_SETTINGS_COMPAT_ZEPHYR_SYS_ASSERT_H

/* Zephyr's assertion macros, mapped to the C library's assert. Like Zephyr's own header, it brings
 * in the toolchain attributes. */

#include <assert.h>

#include <zephyr/toolchain.h>

#define __ASSERT_NO_MSG(test) assert(test)
#define __ASSERT(test, ...)   assert(test)

#endif
