#ifndef ESP_IDF_NVS_KV_COMPAT_ESP_LOG_H
#define ESP_IDF_NVS_KV_COMPAT_ESP_LOG_H

/* The logging macros that the NVS sources use. The messages are discarded and their arguments are
 * not evaluated; no NVS log call has an argument with a side effect. */
#define ESP_LOGE(tag, ...) ((void)0)
#define ESP_LOGW(tag, ...) ((void)0)
#define ESP_LOGI(tag, ...) ((void)0)
#define ESP_LOGD(tag, ...) ((void)0)

#endif
