#ifndef ESP_IDF_NVS_KV_COMPAT_ESP_HEAP_CAPS_H
#define ESP_IDF_NVS_KV_COMPAT_ESP_HEAP_CAPS_H

/* nvs_memory_management.hpp includes this header for the allocation calls of its cache in external
 * RAM. That cache is off (CONFIG_NVS_ALLOCATE_CACHE_IN_SPIRAM is not defined), so NVS allocates
 * with std::malloc and std::free and needs no declaration from here. */

#endif
