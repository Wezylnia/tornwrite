/* The clock of the ESP32 CPU, which the Xtensa port uses to set the tick divisor. */
#pragma once

#include <stdint.h>

uint32_t esp_clk_cpu_freq(void);
