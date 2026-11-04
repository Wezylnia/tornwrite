/* CPU queries of the ESP32 FreeRTOS build: the build runs on core 0 only. */
#pragma once

#include <stdint.h>

static inline uint32_t esp_cpu_get_core_id(void)
{
    return 0U;
}

/* The stack watchpoint of the port calls this function; the build leaves that watchpoint off, so
 * the linker drops the code that calls it. */
typedef enum {
    ESP_CPU_WATCHPOINT_LOAD,
    ESP_CPU_WATCHPOINT_STORE,
    ESP_CPU_WATCHPOINT_ACCESS,
} esp_cpu_watchpoint_trigger_t;

int esp_cpu_set_watchpoint(int watchpoint_num, void *address, int size,
                           esp_cpu_watchpoint_trigger_t trigger);
