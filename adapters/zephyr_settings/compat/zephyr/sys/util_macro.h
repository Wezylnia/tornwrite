#ifndef ZEPHYR_SETTINGS_COMPAT_ZEPHYR_SYS_UTIL_MACRO_H
#define ZEPHYR_SETTINGS_COMPAT_ZEPHYR_SYS_UTIL_MACRO_H

/* The macros of Zephyr's <zephyr/sys/util_macro.h> that the settings subsystem and FCB use. */

#include <stddef.h>

#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#define MAX(a, b) (((a) > (b)) ? (a) : (b))

#define BIT(n) (1UL << (n))

#define CONTAINER_OF(ptr, type, field) ((type *)(((char *)(ptr)) - offsetof(type, field)))

/* IS_ENABLED(CONFIG_X) is 1 when CONFIG_X is defined as 1 and 0 when it is not defined, so that a
 * Kconfig option can be tested in an ordinary expression. */
#define ZEPHYR_SETTINGS_COMPAT_PROBE_1 0,
#define IS_ENABLED(option)             ZEPHYR_SETTINGS_COMPAT_ENABLED_EXPAND(option)
#define ZEPHYR_SETTINGS_COMPAT_ENABLED_EXPAND(option)                                              \
    ZEPHYR_SETTINGS_COMPAT_ENABLED_SELECT(ZEPHYR_SETTINGS_COMPAT_PROBE_##option)
#define ZEPHYR_SETTINGS_COMPAT_ENABLED_SELECT(probe)                                               \
    ZEPHYR_SETTINGS_COMPAT_ENABLED_VALUE(probe 1, 0, 0)
#define ZEPHYR_SETTINGS_COMPAT_ENABLED_VALUE(ignored, value, ...) value

#endif
