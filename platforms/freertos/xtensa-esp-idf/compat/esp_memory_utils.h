/* Address checks of the ESP32 memory map that the FreeRTOS port uses. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The executable range of the ESP32 memory map: the instruction memory and the cached flash. The
 * start address is inclusive and the end address exclusive. */
#define ESP32_EXECUTABLE_START_ADDRESS 0x40000000U
#define ESP32_EXECUTABLE_END_ADDRESS   0x40400000U

static inline bool esp_ptr_executable(const void *pointer)
{
    const uintptr_t address = (uintptr_t)pointer;

    return address >= ESP32_EXECUTABLE_START_ADDRESS && address < ESP32_EXECUTABLE_END_ADDRESS;
}
