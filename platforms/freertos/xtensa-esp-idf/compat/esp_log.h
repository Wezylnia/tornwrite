/* Logging of the ESP32 FreeRTOS build: an error line on the ROM console, in the format of the
 * ESP-IDF log. */
#pragma once

#include "esp_rom_sys.h"

#define ESP_LOGE(tag, format, ...) esp_rom_printf("E (%s) " format "\n", (tag), ##__VA_ARGS__)
