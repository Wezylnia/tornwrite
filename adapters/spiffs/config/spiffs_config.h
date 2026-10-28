#ifndef SPIFFS_KV_SPIFFS_CONFIG_H
#define SPIFFS_KV_SPIFFS_CONFIG_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int8_t s8_t;
typedef uint8_t u8_t;
typedef int16_t s16_t;
typedef uint16_t u16_t;
typedef int32_t s32_t;
typedef uint32_t u32_t;

/* Block, page, object and span indices fit in 16 bits for this layout (16 blocks, 16 pages each).
 */
typedef u16_t spiffs_block_ix;
typedef u16_t spiffs_page_ix;
typedef u16_t spiffs_obj_id;
typedef u16_t spiffs_span_ix;

/* One logical block per 4096-byte sector and 256-byte logical pages. The magic word is checked on
 * mount, so a device without a SPIFFS image is refused. Caching is off: every write reaches the
 * flash before the call returns. */
#define SPIFFS_SINGLETON        0
#define SPIFFS_CACHE            0
#define SPIFFS_CACHE_WR         0
#define SPIFFS_CACHE_STATS      0
#define SPIFFS_OBJ_NAME_LEN     40
#define SPIFFS_OBJ_META_LEN     0
#define SPIFFS_USE_MAGIC        1
#define SPIFFS_USE_MAGIC_LENGTH 1
#define SPIFFS_PAGE_CHECK       1
#define SPIFFS_GC_MAX_RUNS      5
#define SPIFFS_GC_STATS         0
/* The garbage-collection weights are the library's defaults (src/default/spiffs_config.h), which
 * ESP-IDF's SPIFFS component also uses. */
#define SPIFFS_GC_HEUR_W_DELET     5
#define SPIFFS_GC_HEUR_W_USED      (-1)
#define SPIFFS_GC_HEUR_W_ERASE_AGE 50
/* The flash callbacks receive the file system, whose user data holds the adapter. */
#define SPIFFS_HAL_CALLBACK_EXTRA          1
#define SPIFFS_FILEHDL_OFFSET              0
#define SPIFFS_READ_ONLY                   0
#define SPIFFS_TEMPORAL_FD_CACHE           0
#define SPIFFS_TEMPORAL_CACHE_HIT_SCORE    4
#define SPIFFS_IX_MAP                      0
#define SPIFFS_ALIGNED_OBJECT_INDEX_TABLES 0
/* Garbage collection copies pages in steps of this many bytes. Zero never finishes a copy. */
#define SPIFFS_COPY_BUFFER_STACK  64
#define SPIFFS_BUFFER_HELP        0
#define SPIFFS_TEST_VISUALISATION 0
#define SPIFFS_TEST_VIS_FREE_STR  "_"
#define SPIFFS_TEST_VIS_DELE_STR  "x"
#define SPIFFS_TEST_VIS_INDX_STR  "i"
#define SPIFFS_TEST_VIS_DATA_STR  "d"

/* The library is single-threaded here; no locking is needed. */
#define SPIFFS_LOCK(fs)   ((void)(fs))
#define SPIFFS_UNLOCK(fs) ((void)(fs))

/* Library diagnostics are not printed. Callers check every result through the key-value interface.
 */
#define SPIFFS_DBG(...)       ((void)0)
#define SPIFFS_GC_DBG(...)    ((void)0)
#define SPIFFS_CACHE_DBG(...) ((void)0)
#define SPIFFS_CHECK_DBG(...) ((void)0)
#define SPIFFS_API_DBG(...)   ((void)0)

#define _SPIPRIi  "%d"
#define _SPIPRIad "%08x"
#define _SPIPRIbl "%04x"
#define _SPIPRIpg "%04x"
#define _SPIPRIsp "%04x"
#define _SPIPRIfd "%d"
#define _SPIPRIid "%04x"
#define _SPIPRIfl "%02x"

#endif /* SPIFFS_KV_SPIFFS_CONFIG_H */
