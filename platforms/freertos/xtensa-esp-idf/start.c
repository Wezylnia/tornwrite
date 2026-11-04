/* The C start of the ESP32 FreeRTOS build: clears the zero-initialised data, gives the kernel its
 * heap over the region that the linker script leaves, and calls main. */
#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <portable.h>

/* The linker script defines these four symbols: the bounds of the zero-initialised data and of the
 * heap region. */
extern uint32_t linker_bss_start[];
extern uint32_t linker_bss_end[];
extern uint8_t linker_heap_start[];
extern uint8_t linker_heap_end[];

int main(void);

void call_start_cpu0(void)
{
    HeapRegion_t regions[2];
    const uintptr_t bss_end_address = (uintptr_t)linker_bss_end;

    for (uint32_t *word = linker_bss_start; (uintptr_t)word < bss_end_address; ++word) {
        *word = 0U;
    }
    regions[0].pucStartAddress = linker_heap_start;
    regions[0].xSizeInBytes = (size_t)((uintptr_t)linker_heap_end - (uintptr_t)linker_heap_start);
    regions[1].pucStartAddress = NULL;
    regions[1].xSizeInBytes = 0U;
    vPortDefineHeapRegions(regions);
    (void)main();
    for (;;) {
    }
}
