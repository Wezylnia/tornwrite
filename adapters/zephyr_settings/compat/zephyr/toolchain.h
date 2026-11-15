#ifndef ZEPHYR_SETTINGS_COMPAT_ZEPHYR_TOOLCHAIN_H
#define ZEPHYR_SETTINGS_COMPAT_ZEPHYR_TOOLCHAIN_H

/* The attributes and the compile-time assertion of Zephyr's toolchain header that the settings
 * subsystem, FCB and the CRC8 source use, for GCC and Clang. */

#define __packed       __attribute__((__packed__))
#define __weak         __attribute__((__weak__))
#define __maybe_unused __attribute__((__unused__))

#define BUILD_ASSERT(expression, message) _Static_assert(expression, message)

#endif
