/* Address checks of the ESP32 memory map that the FreeRTOS port uses. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The instruction memory and the cached flash of the ESP32 start at 0x40000000. */
static inline bool esp_ptr_executable(const void *pointer)
{
    const uintptr_t address = (uintptr_t)pointer;

    return address >= 0x40000000U && address < 0x40400000U;
}
