#ifndef ZMS_KV_COMPAT_ZEPHYR_SYS_UTIL_H
#define ZMS_KV_COMPAT_ZEPHYR_SYS_UTIL_H

/* The utility macros of Zephyr sys/util.h that ZMS uses. The masks are built at the width of their
 * operand: GENMASK for 32-bit values and GENMASK64 for 64-bit values. */

#define MIN(a, b)                 (((a) < (b)) ? (a) : (b))
#define ARRAY_SIZE(array)         (sizeof(array) / sizeof((array)[0]))
#define SIZEOF_FIELD(type, field) (sizeof(((type *)0)->field))
#define BIT(n)                    (1UL << (n))
#define GENMASK(h, l)             ((~0U >> (31U - (h))) & (~0U << (l)))
#define GENMASK64(h, l)           ((~0ULL >> (63U - (h))) & (~0ULL << (l)))
#define FIELD_GET(mask, reg)      ((((unsigned long long)(reg)) & (mask)) >> __builtin_ctzll(mask))
#define FIELD_PREP(mask, val)     ((((unsigned long long)(val)) << __builtin_ctzll(mask)) & (mask))
#define DIV_ROUND_UP(n, d)        (((n) + (d) - 1U) / (d))

/* IS_ENABLED(CONFIG_X) is 1 when CONFIG_X is defined as 1 and 0 when it is not defined, so that a
 * Kconfig option can be tested in an ordinary expression. No Kconfig option is defined in this
 * build, so every option tests as 0. */
#define ZMS_KV_COMPAT_PROBE_1 0,
#define IS_ENABLED(option)    ZMS_KV_COMPAT_ENABLED_EXPAND(option)
#define ZMS_KV_COMPAT_ENABLED_EXPAND(option)                                                       \
    ZMS_KV_COMPAT_ENABLED_SELECT(ZMS_KV_COMPAT_PROBE_##option)
#define ZMS_KV_COMPAT_ENABLED_SELECT(probe)              ZMS_KV_COMPAT_ENABLED_VALUE(probe 1, 0, 0)
#define ZMS_KV_COMPAT_ENABLED_VALUE(ignored, value, ...) value

#endif
