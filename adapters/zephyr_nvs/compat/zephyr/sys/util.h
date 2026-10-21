#ifndef ZEPHYR_NVS_COMPAT_ZEPHYR_SYS_UTIL_H
#define ZEPHYR_NVS_COMPAT_ZEPHYR_SYS_UTIL_H

/* The utility macros of Zephyr's <zephyr/sys/util.h> that NVS uses. */

#define MIN(a, b)         (((a) < (b)) ? (a) : (b))
#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
#define KB(kibibytes)     ((kibibytes) * 1024)

/* IS_ENABLED(CONFIG_X) is 1 when CONFIG_X is defined as 1 and 0 when it is not defined, so that a
 * Kconfig option can be tested in an ordinary expression. No NVS option is defined in this build.
 */
#define ZEPHYR_NVS_COMPAT_PROBE_1 0,
#define IS_ENABLED(option)        ZEPHYR_NVS_COMPAT_ENABLED_EXPAND(option)
#define ZEPHYR_NVS_COMPAT_ENABLED_EXPAND(option)                                                   \
    ZEPHYR_NVS_COMPAT_ENABLED_SELECT(ZEPHYR_NVS_COMPAT_PROBE_##option)
#define ZEPHYR_NVS_COMPAT_ENABLED_SELECT(probe)              ZEPHYR_NVS_COMPAT_ENABLED_VALUE(probe 1, 0, 0)
#define ZEPHYR_NVS_COMPAT_ENABLED_VALUE(ignored, value, ...) value

#endif
