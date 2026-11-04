/* The printing function of the ESP32 ROM, which the FreeRTOS port uses for its diagnostics. */
#pragma once

#include <stdarg.h>

int esp_rom_printf(const char *format, ...) __attribute__((format(printf, 1, 2)));
