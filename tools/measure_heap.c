/* Runs the standard workload of one library with one seed, as run_comparison does, and writes the
 * largest heap that the library holds at once. The calls of the library through its scan target and
 * its key-value store run inside a heap scope of scripts/footprint/heap_wrap.c, so the blocks that
 * the library allocates are attributed to it, and the blocks of the flash simulator and of the
 * harness are not. The program is linked with the allocation wrappers.
 *
 * Usage: measure_heap <library> <seed-hex>
 * It writes one line: library <name> seed <seed-hex> steps <count> heap_peak_bytes <bytes>
 * heap_peak_allocations <blocks>. It exits 0 after a measured run, 1 when the run fails, and 2 for
 * a wrong argument. */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <comparison/comparison.h>
#include <ctype.h>
#include <esp_idf_nvs_kv/scan_target.h>
#include <flashdb_kv/scan_target.h>
#include <flashkv/config.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <littlefs_kv/scan_target.h>
#include <scan/target.h>
#include <spiffs_kv/scan_target.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zms_kv/scan_target.h>

#include "heap_wrap.h"

/* One storage library of the comparison, with the number of keys its design holds. The names and
 * key limits are those of run_comparison. */
struct heap_library {
    const char *name;
    const struct scan_target *(*target)(void);
    uint32_t key_limit;
};

static const struct heap_library heap_libraries[] = {
    {"littlefs", littlefs_scan_target, 0U},       {"flashdb", flashdb_scan_target, 0U},
    {"spiffs", spiffs_scan_target, 0U},           {"flashkv", flashkv_scan_target, FKV_MAX_KEYS},
    {"zephyr_nvs", zephyr_nvs_scan_target, 0U},   {"zms", zms_scan_target, 0U},
    {"esp_idf_nvs", esp_idf_nvs_scan_target, 0U},
};

/* The target and the store of the library under measurement. The functions of struct scan_target
 * take no context, so the scoped wrappers below reach the library through this binding. One library
 * runs per process. */
static struct heap_binding {
    struct scan_target target;
    struct kv_store store;
} binding;

static bool scoped_supports_geometry(const struct fsim_geometry *geometry)
{
    return binding.target.supports_geometry(geometry);
}

static enum scan_status scoped_create(struct fsim_device *device, void **adapter_out)
{
    enum scan_status status;

    footprint_heap_enter();
    status = binding.target.create(device, adapter_out);
    footprint_heap_leave();
    return status;
}

static void scoped_destroy(void *adapter)
{
    footprint_heap_enter();
    binding.target.destroy(adapter);
    footprint_heap_leave();
}

static enum scan_status scoped_format_and_mount(void *adapter)
{
    enum scan_status status;

    footprint_heap_enter();
    status = binding.target.format_and_mount(adapter);
    footprint_heap_leave();
    return status;
}

static enum scan_status scoped_mount(void *adapter)
{
    enum scan_status status;

    footprint_heap_enter();
    status = binding.target.mount(adapter);
    footprint_heap_leave();
    return status;
}

static enum kv_status scoped_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                 const uint8_t *value, size_t value_length_bytes)
{
    enum kv_status status;

    footprint_heap_enter();
    status = binding.store.put(context, key, key_length_bytes, value, value_length_bytes);
    footprint_heap_leave();
    return status;
}

static enum kv_status scoped_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                 uint8_t *value, size_t value_capacity_bytes,
                                 size_t *value_length_out)
{
    enum kv_status status;

    footprint_heap_enter();
    status = binding.store.get(context, key, key_length_bytes, value, value_capacity_bytes,
                               value_length_out);
    footprint_heap_leave();
    return status;
}

static enum kv_status scoped_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    enum kv_status status;

    footprint_heap_enter();
    status = binding.store.remove(context, key, key_length_bytes);
    footprint_heap_leave();
    return status;
}

static enum kv_status scoped_sync(void *context)
{
    enum kv_status status;

    footprint_heap_enter();
    status = binding.store.sync(context);
    footprint_heap_leave();
    return status;
}

static enum kv_status scoped_reopen(void *context)
{
    enum kv_status status;

    footprint_heap_enter();
    status = binding.store.reopen(context);
    footprint_heap_leave();
    return status;
}

static struct kv_store scoped_as_store(void *adapter)
{
    struct kv_store store;

    footprint_heap_enter();
    store = binding.target.as_store(adapter);
    footprint_heap_leave();
    binding.store = store;
    store.put = scoped_put;
    store.get = scoped_get;
    store.remove = scoped_remove;
    store.sync = scoped_sync;
    store.reopen = scoped_reopen;
    return store;
}

/* Returns the library named `name`, or NULL when no library has that name. */
static const struct heap_library *find_library(const char *name)
{
    size_t index;

    for (index = 0U; index < sizeof(heap_libraries) / sizeof(heap_libraries[0]); ++index) {
        if (strcmp(heap_libraries[index].name, name) == 0) {
            return &heap_libraries[index];
        }
    }
    return NULL;
}

/* Parses a seed in hexadecimal digits, as run_comparison takes it. Returns false, leaving
 * `*seed_out` unchanged, for a text that does not start with a hexadecimal digit, trailing text, or
 * a value above 64 bits. */
static bool parse_seed(const char *text, uint64_t *seed_out)
{
    char *end = NULL;
    unsigned long long value;

    if (isxdigit((unsigned char)text[0]) == 0) {
        return false;
    }
    errno = 0;
    value = strtoull(text, &end, 16);
    if (errno != 0 || *end != '\0' || value > UINT64_MAX) {
        return false;
    }
    *seed_out = (uint64_t)value;
    return true;
}

/* Returns the scan target of the library with every call wrapped in a heap scope. */
static struct scan_target scoped_target_of(const struct heap_library *entry)
{
    struct scan_target scoped;

    binding.target = *entry->target();
    scoped = binding.target;
    scoped.supports_geometry = scoped_supports_geometry;
    scoped.create = scoped_create;
    scoped.destroy = scoped_destroy;
    scoped.format_and_mount = scoped_format_and_mount;
    scoped.mount = scoped_mount;
    scoped.as_store = scoped_as_store;
    return scoped;
}

int main(int argc, char **argv)
{
    const struct heap_library *entry;
    struct scan_target scoped;
    struct comparison_config config;
    struct comparison_library library;
    struct comparison_run run;
    enum comparison_status status;
    uint64_t seed = 0U;

    if (argc != 3) {
        (void)fprintf(stderr, "usage: measure_heap <library> <seed-hex>\n");
        return 2;
    }
    entry = find_library(argv[1]);
    if (entry == NULL) {
        (void)fprintf(stderr, "unknown library: %s\n", argv[1]);
        return 2;
    }
    if (!parse_seed(argv[2], &seed)) {
        (void)fprintf(stderr, "the seed is not a hexadecimal number of 64 bits: %s\n", argv[2]);
        return 2;
    }
    scoped = scoped_target_of(entry);
    library.target = &scoped;
    library.key_limit = entry->key_limit;

    status = comparison_standard_config(&config, seed);
    if (status != COMPARISON_STATUS_OK) {
        (void)fprintf(stderr, "standard configuration failed: %d\n", (int)status);
        return 1;
    }
    footprint_heap_reset();
    status = comparison_measure_run(&config, &library, &run);
    if (status != COMPARISON_STATUS_OK) {
        (void)fprintf(stderr, "measured run failed: %d\n", (int)status);
        return 1;
    }
    (void)printf("library %s seed %s steps %zu heap_peak_bytes %zu heap_peak_allocations %zu\n",
                 entry->name, argv[2], run.step_count, footprint_heap_attributed_peak_bytes(),
                 footprint_heap_attributed_peak_allocations());
    comparison_run_destroy(&run);
    return 0;
}
