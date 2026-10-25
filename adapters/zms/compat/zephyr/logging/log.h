#ifndef ZMS_KV_COMPAT_ZEPHYR_LOGGING_LOG_H
#define ZMS_KV_COMPAT_ZEPHYR_LOGGING_LOG_H

/* Zephyr logging macros. The host build discards the messages of ZMS; the module registration
 * becomes a declaration, so the semicolon that follows it stays valid at file scope. */

#define LOG_MODULE_REGISTER(...) extern int zms_compat_log_module
#define LOG_ERR(...)             ((void)0)
#define LOG_WRN(...)             ((void)0)
#define LOG_INF(...)             ((void)0)
#define LOG_DBG(...)             ((void)0)

#endif
