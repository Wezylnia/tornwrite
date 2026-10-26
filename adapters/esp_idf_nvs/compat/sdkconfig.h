#ifndef ESP_IDF_NVS_KV_COMPAT_SDKCONFIG_H
#define ESP_IDF_NVS_KV_COMPAT_SDKCONFIG_H

/* The configuration of the host build of the NVS component. The target is Linux, as in the host
 * build of ESP-IDF. No other option is defined, so every option of components/nvs_flash/Kconfig
 * keeps its default: no encryption (NVS_ENCRYPTION), return codes for internal errors rather than
 * assertions (NVS_ASSERT_ERROR_CHECK), no legacy handling of a key reused with another type
 * (NVS_LEGACY_DUP_KEYS_COMPATIBILITY) and no cache in external RAM (NVS_ALLOCATE_CACHE_IN_SPIRAM).
 */
#define CONFIG_IDF_TARGET_LINUX 1

#endif
