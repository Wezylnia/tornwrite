/* Newlib reentrancy of the ESP32 FreeRTOS build. The port calls esp_reent_init only when the
 * kernel's newlib reentrancy support is on, which this build does not enable; the declaration keeps
 * the port's include valid. */
#pragma once

struct _reent;

void esp_reent_init(struct _reent *reent);
