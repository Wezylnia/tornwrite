#ifndef ZEPHYR_SETTINGS_COMPAT_ZEPHYR_LOGGING_LOG_H
#define ZEPHYR_SETTINGS_COMPAT_ZEPHYR_LOGGING_LOG_H

/* Zephyr's logging macros. The host build discards the messages of the settings subsystem and FCB.
 * The module registration and declaration become file-scope declarations, so the semicolon that
 * follows them stays valid. */

#define LOG_MODULE_REGISTER(...) extern int zephyr_settings_compat_log_module
#define LOG_MODULE_DECLARE(...)  extern int zephyr_settings_compat_log_module
#define LOG_ERR(...)             ((void)0)
#define LOG_WRN(...)             ((void)0)
#define LOG_INF(...)             ((void)0)
#define LOG_DBG(...)             ((void)0)

#endif
