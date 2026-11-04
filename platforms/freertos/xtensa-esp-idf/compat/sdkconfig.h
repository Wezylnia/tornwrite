/* The sdkconfig of the ESP32 FreeRTOS build, in the form of ESP-IDF's generated sdkconfig.h: an
 * enabled option is defined, a disabled option is not defined at all, and a numeric option is
 * always defined with its value. One core, the tick at 100 Hz from the CCOUNT timer. */
#pragma once

#define CONFIG_IDF_TARGET_ESP32                             1
#define CONFIG_IDF_TARGET_ARCH_XTENSA                       1
#define CONFIG_IDF_TARGET                                   "esp32"
#define CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ                     240
#define CONFIG_FREERTOS_UNICORE                             1
#define CONFIG_FREERTOS_NUMBER_OF_CORES                     1
#define CONFIG_FREERTOS_HZ                                  100
#define CONFIG_FREERTOS_SYSTICK_USES_CCOUNT                 1
#define CONFIG_FREERTOS_CORETIMER_0                         1
#define CONFIG_FREERTOS_NO_AFFINITY                         0x7FFFFFFF
#define CONFIG_FREERTOS_IDLE_TASK_STACKSIZE                 1536
#define CONFIG_FREERTOS_ISR_STACKSIZE                       1536
#define CONFIG_FREERTOS_QUEUE_REGISTRY_SIZE                 0
#define CONFIG_FREERTOS_TASK_NOTIFICATION_ARRAY_ENTRIES     1
#define CONFIG_FREERTOS_MAX_TASK_NAME_LEN                   16
#define CONFIG_FREERTOS_THREAD_LOCAL_STORAGE_POINTERS       1
#define CONFIG_FREERTOS_USE_LIST_DATA_INTEGRITY_CHECK_BYTES 0
#define CONFIG_FREERTOS_CHECK_STACKOVERFLOW_NONE            1
#define CONFIG_FREERTOS_RUN_TIME_COUNTER_TYPE_U32           1
#define CONFIG_FREERTOS_ENABLE_TASK_SNAPSHOT                1
