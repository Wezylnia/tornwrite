/* System functions of the ESP32 FreeRTOS build that the port calls. */
#pragma once

void esp_system_abort(const char *details) __attribute__((noreturn));
