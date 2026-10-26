/* Runs the cross-library comparison for one storage library and writes its JSON Lines records
 * to the file named by the third argument. With a seed, the program writes the records of one
 * measured run of the standard workload. With "capacity", it writes the capacity record of the
 * library, which does not depend on a seed. The diagnostic lines that the library prints go to
 * standard output. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <comparison/comparison.h>
#include <esp_idf_nvs_kv/scan_target.h>
#include <flashdb_kv/scan_target.h>
#include <flashkv/config.h>
#include <flashkv/flash_port.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <littlefs_kv/scan_target.h>
#include <spiffs_kv/scan_target.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zms_kv/scan_target.h>

/* The name of the library whose flash port gives the flashkv worst-case bound. */
#define TOOL_FLASHKV_NAME "flashkv"

/* One storage library of the comparison, with the number of keys its design holds. */
struct tool_library {
    const char *name;
    const struct scan_target *(*target)(void);
    uint32_t key_limit;
};

static const struct tool_library tool_libraries[] = {
    {"littlefs", littlefs_scan_target, 0U},       {"flashdb", flashdb_scan_target, 0U},
    {"spiffs", spiffs_scan_target, 0U},           {"flashkv", flashkv_scan_target, FKV_MAX_KEYS},
    {"zephyr_nvs", zephyr_nvs_scan_target, 0U},   {"zms", zms_scan_target, 0U},
    {"esp_idf_nvs", esp_idf_nvs_scan_target, 0U},
};

/* Returns the library named `name`, or NULL when no library has that name. */
static const struct tool_library *tool_find_library(const char *name)
{
    for (size_t index = 0U; index < sizeof(tool_libraries) / sizeof(tool_libraries[0]); ++index) {
        if (strcmp(tool_libraries[index].name, name) == 0) {
            return &tool_libraries[index];
        }
    }
    return NULL;
}

/* Creates a device of the standard flash of `config` and binds a flash port to it. The caller
 * destroys the device. */
static enum comparison_status tool_flashkv_port(const struct comparison_config *config,
                                                struct fsim_device **device_out,
                                                struct fkv_flash_port *port_out)
{
    if (fsim_device_create(&config->geometry, &config->profile, device_out) != FSIM_STATUS_OK) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    if (flashkv_port_from_device(*device_out, port_out) != FLASHKV_KV_STATUS_OK) {
        fsim_device_destroy(*device_out);
        *device_out = NULL;
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    return COMPARISON_STATUS_OK;
}

/* Writes the records of one seed of the standard workload. The flashkv library also gets its
 * worst-case bound, from a port on a device of the standard flash. */
static enum comparison_status tool_write_seed(FILE *out, const struct tool_library *entry,
                                              uint64_t seed)
{
    struct comparison_config config = {0};
    struct comparison_library library = {.target = entry->target(), .key_limit = entry->key_limit};
    struct fsim_device *device = NULL;
    struct fkv_flash_port port = {0};
    enum comparison_status status = comparison_standard_config(&config, seed);

    if (status == COMPARISON_STATUS_OK && strcmp(entry->name, TOOL_FLASHKV_NAME) == 0) {
        status = tool_flashkv_port(&config, &device, &port);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_seed_records(out, entry->name, &library, &config,
                                               device != NULL ? &port : NULL);
    }
    if (device != NULL) {
        fsim_device_destroy(device);
    }
    return status;
}

/* Writes the capacity record of the library. */
static enum comparison_status tool_write_capacity(FILE *out, const struct tool_library *entry)
{
    struct comparison_config config = {0};
    struct comparison_library library = {.target = entry->target(), .key_limit = entry->key_limit};
    struct comparison_capacity capacity = {0};
    enum comparison_status status = comparison_standard_config(&config, 0U);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_measure_capacity(&config, &library, &capacity);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_capacity_record(out, entry->name, &capacity);
    }
    return status;
}

int main(int argc, char **argv)
{
    const struct tool_library *entry = NULL;
    FILE *records = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (argc != 4) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr,
                      "usage: run_comparison <library> <seed-hex | capacity> <records-path>\n");
        return 2;
    }
    entry = tool_find_library(argv[1]);
    if (entry == NULL) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr, "unknown library: %s\n", argv[1]);
        return 2;
    }
    records = fopen(argv[3], "w");
    if (records == NULL) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr, "cannot open records file: %s\n", argv[3]);
        return 1;
    }
    if (strcmp(argv[2], "capacity") == 0) {
        status = tool_write_capacity(records, entry);
    } else {
        status = tool_write_seed(records, entry, strtoull(argv[2], NULL, 16));
    }
    if (fclose(records) != 0 || status != COMPARISON_STATUS_OK) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr, "run_comparison failed: status %d\n", (int)status);
        return 1;
    }
    return 0;
}
