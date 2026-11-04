/* The C start of the ESP32 FreeRTOS build: clears the zero-initialised data, gives the kernel its
 * heap over the region that the linker script leaves, and calls main. */
#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <portable.h>

extern uint32_t _bss_start[];
extern uint32_t _bss_end[];
extern uint8_t _heap_start[];
extern uint8_t _heap_end[];

int main(void);

void call_start_cpu0(void)
{
    HeapRegion_t regions[2];

    for (uint32_t *word = _bss_start; word < _bss_end; ++word) {
        *word = 0U;
    }
    regions[0].pucStartAddress = _heap_start;
    regions[0].xSizeInBytes = (size_t)(_heap_end - _heap_start);
    regions[1].pucStartAddress = NULL;
    regions[1].xSizeInBytes = 0U;
    vPortDefineHeapRegions(regions);
    (void)main();
    for (;;) {
    }
}
