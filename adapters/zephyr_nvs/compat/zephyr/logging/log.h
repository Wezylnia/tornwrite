#ifndef ZEPHYR_NVS_COMPAT_ZEPHYR_LOGGING_LOG_H
#define ZEPHYR_NVS_COMPAT_ZEPHYR_LOGGING_LOG_H

/* Zephyr's logging macros. The host build discards NVS's messages; the module registration becomes
 * a declaration, so the semicolon that follows it stays valid at file scope. */

#define LOG_MODULE_REGISTER(...) extern int zephyr_nvs_compat_log_module
#define LOG_ERR(...)             ((void)0)
#define LOG_WRN(...)             ((void)0)
#define LOG_INF(...)             ((void)0)
#define LOG_DBG(...)             ((void)0)

#endif
