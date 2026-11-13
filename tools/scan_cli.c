#include "scan_cli.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ctype.h>
#include <esp_idf_nvs_kv/scan_target.h>
#include <flashdb_kv/scan_target.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/board.h>
#include <littlefs_kv/scan_target.h>
#include <spiffs_kv/scan_target.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zms_kv/scan_target.h>

struct scan_cli_geometry_choice {
    const char *name;
    struct fsim_geometry geometry;
};

static const struct scan_cli_geometry_choice geometry_choices[] = {
    {.name = "8x256-prog16",
     .geometry = {.sector_size_bytes = 256U,
                  .sector_count = 8U,
                  .read_unit_bytes = 16U,
                  .program_unit_bytes = 16U}},
    {.name = "16x4096-prog1",
     .geometry = {.sector_size_bytes = 4096U,
                  .sector_count = 16U,
                  .read_unit_bytes = 1U,
                  .program_unit_bytes = 1U}},
    /* The geometries of the two STM32F407 boards of flashsim, for scans of their sectors. */
    {.name = "4x16384-prog1",
     .geometry = {.sector_size_bytes = 16384U,
                  .sector_count = 4U,
                  .read_unit_bytes = 1U,
                  .program_unit_bytes = 1U}},
    {.name = "7x131072-prog1",
     .geometry = {.sector_size_bytes = 131072U,
                  .sector_count = 7U,
                  .read_unit_bytes = 1U,
                  .program_unit_bytes = 1U}},
    /* The nRF52840 flash of the fault model: one-byte reads and 4-byte program words. */
    {.name = "16x4096-prog4",
     .geometry = {.sector_size_bytes = 4096U,
                  .sector_count = 16U,
                  .read_unit_bytes = 1U,
                  .program_unit_bytes = 4U}},
};

const struct scan_target *scan_cli_find_target(const char *library_name)
{
    if (strcmp(library_name, "littlefs") == 0) {
        return littlefs_scan_target();
    }
    if (strcmp(library_name, "littlefs_in_place") == 0) {
        return littlefs_in_place_scan_target();
    }
    if (strcmp(library_name, "flashdb") == 0) {
        return flashdb_scan_target();
    }
    if (strcmp(library_name, "spiffs") == 0) {
        return spiffs_scan_target();
    }
    if (strcmp(library_name, "spiffs_check") == 0) {
        return spiffs_check_scan_target();
    }
    if (strcmp(library_name, "flashkv") == 0) {
        return flashkv_scan_target();
    }
    if (strcmp(library_name, "zephyr_nvs") == 0) {
        return zephyr_nvs_scan_target();
    }
    if (strcmp(library_name, "zms") == 0) {
        return zms_scan_target();
    }
    if (strcmp(library_name, "esp_idf_nvs") == 0) {
        return esp_idf_nvs_scan_target();
    }
    return NULL;
}

const struct fsim_geometry *scan_cli_find_geometry(const char *geometry_name)
{
    for (size_t index = 0U; index < sizeof(geometry_choices) / sizeof(geometry_choices[0]);
         ++index) {
        if (strcmp(geometry_choices[index].name, geometry_name) == 0) {
            return &geometry_choices[index].geometry;
        }
    }
    return NULL;
}

bool scan_cli_find_device_spec(const char *name, struct scan_cli_device_spec *spec_out)
{
    const struct fsim_geometry *geometry = scan_cli_find_geometry(name);
    if (geometry != NULL) {
        spec_out->geometry = *geometry;
        spec_out->profile = fsim_profile_generic_nor;
        return true;
    }
    const struct fsim_board *board = fsim_board_find(name);
    if (board == NULL) {
        return false;
    }
    spec_out->geometry = board->geometry;
    spec_out->profile = board->profile;
    return true;
}

bool scan_cli_parse_uint64(const char *text, uint64_t *value_out)
{
    char *end = NULL;
    if (isdigit((unsigned char)text[0]) == 0) {
        return false;
    }
    errno = 0;
    const uintmax_t value = strtoumax(text, &end, 0);
    if (errno != 0 || end == text || *end != '\0' || value > UINT64_MAX) {
        return false;
    }
    *value_out = (uint64_t)value;
    return true;
}

bool scan_cli_parse_uint32(const char *text, uint32_t *value_out)
{
    uint64_t value = 0U;
    if (!scan_cli_parse_uint64(text, &value) || value > UINT32_MAX) {
        return false;
    }
    *value_out = (uint32_t)value;
    return true;
}

bool scan_cli_parse_switch(const char *text, bool *value_out)
{
    if (strcmp(text, "on") == 0) {
        *value_out = true;
        return true;
    }
    if (strcmp(text, "off") == 0) {
        *value_out = false;
        return true;
    }
    return false;
}

/* The prefix of the optional last argument of a tool that gives the preload key count. */
#define SCAN_CLI_PRELOAD_PREFIX "preload="

bool scan_cli_take_preload(int argc, char **argv, int *positional_out, uint32_t *preload_out)
{
    const size_t prefix_length = strlen(SCAN_CLI_PRELOAD_PREFIX);
    if (argc > 1 && strncmp(argv[argc - 1], SCAN_CLI_PRELOAD_PREFIX, prefix_length) == 0) {
        uint32_t preload_key_count = 0U;
        if (!scan_cli_parse_uint32(argv[argc - 1] + prefix_length, &preload_key_count)) {
            return false;
        }
        *positional_out = argc - 1;
        *preload_out = preload_key_count;
        return true;
    }
    *positional_out = argc;
    *preload_out = 0U;
    return true;
}

/* Parses comma-separated decimal choice values. The empty string is the empty sequence. On success,
 * `values_out` is NULL when the sequence is empty and otherwise owned by the caller. */
static bool scan_cli_parse_choice_list(const char *text, uint32_t **values_out, size_t *count_out)
{
    *values_out = NULL;
    *count_out = 0U;
    if (text[0] == '\0') {
        return true;
    }
    size_t count = 1U;
    for (const char *cursor = text; *cursor != '\0'; ++cursor) {
        if (*cursor == ',') {
            ++count;
        }
    }
    uint32_t *values = malloc(count * sizeof(*values));
    if (values == NULL) {
        return false;
    }
    const char *cursor = text;
    for (size_t index = 0U; index < count; ++index) {
        char *end = NULL;
        errno = 0;
        const unsigned long long value = strtoull(cursor, &end, 10);
        const bool separator_ok = index + 1U == count ? *end == '\0' : *end == ',';
        if (isdigit((unsigned char)cursor[0]) == 0 || errno != 0 || end == cursor ||
            !separator_ok || value > UINT32_MAX) {
            free(values);
            return false;
        }
        values[index] = (uint32_t)value;
        cursor = end + 1;
    }
    *values_out = values;
    *count_out = count;
    return true;
}

/* Reads the file at `path` into a NUL-terminated string without its trailing line ends. Returns
 * NULL when the file cannot be read; otherwise the caller owns the string. */
static char *scan_cli_read_choice_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    char *text = NULL;
    long size = -1L;
    if (fseek(file, 0L, SEEK_END) == 0) {
        size = ftell(file);
    }
    if (size >= 0L && fseek(file, 0L, SEEK_SET) == 0) {
        text = malloc((size_t)size + 1U);
    }
    if (text != NULL && fread(text, 1U, (size_t)size, file) != (size_t)size) {
        free(text);
        text = NULL;
    }
    if (fclose(file) != 0 || text == NULL) {
        free(text);
        return NULL;
    }
    size_t length = (size_t)size;
    while (length > 0U && (text[length - 1U] == '\n' || text[length - 1U] == '\r')) {
        --length;
    }
    text[length] = '\0';
    return text;
}

/* Parses the choice argument: the sequence itself, or `@` followed by the path of a file that
 * holds it. */
bool scan_cli_parse_choice_argument(const char *argument, uint32_t **values_out, size_t *count_out)
{
    if (argument[0] != '@') {
        return scan_cli_parse_choice_list(argument, values_out, count_out);
    }
    char *text = scan_cli_read_choice_file(&argument[1]);
    if (text == NULL) {
        *values_out = NULL;
        *count_out = 0U;
        return false;
    }
    const bool parsed = scan_cli_parse_choice_list(text, values_out, count_out);
    free(text);
    return parsed;
}

bool scan_cli_parse_weights(const char *text, uint32_t *weights_out, size_t count)
{
    uint32_t *values = NULL;
    size_t value_count = 0U;
    const bool parsed =
        scan_cli_parse_choice_argument(text, &values, &value_count) && value_count == count;

    if (parsed && count > 0U) {
        memcpy(weights_out, values, count * sizeof(*weights_out));
    }
    free(values);
    return parsed;
}

/* The optional words that a tool was given. */
struct scan_cli_words {
    bool retry;
    bool preload;
    bool units;
    const char *trace_path;
    bool pre_programming;
    bool resident;
    bool collection;
};

/* Takes the word at `*index_inout` when it is the word trace followed by a path, and moves the
 * index to the path. Returns false for a trace word with no path or an empty path. */
static bool scan_cli_take_trace_pair(int argc, char **argv, int *index_inout, const char **path_out)
{
    const int path_index = *index_inout + 1;
    if (path_index >= argc || argv[path_index][0] == '\0') {
        return false;
    }
    *path_out = argv[path_index];
    *index_inout = path_index;
    return true;
}

/* Returns false for a word that lacks the word it needs: resident-keys without preload, and
 * collection without preload or together with resident-keys. */
static bool scan_cli_words_are_consistent(const struct scan_cli_words *words)
{
    if (words->resident && !words->preload) {
        return false;
    }
    if (words->collection && (!words->preload || words->resident)) {
        return false;
    }
    return true;
}

/* Reads the words from index `first` to `argc` - 1. The words units, trace, pre-programming-nor,
 * resident-keys and collection are read only when `units_allowed`, `trace_allowed`,
 * `pre_programming_allowed`, `resident_allowed` and `collection_allowed` say that the tool takes
 * them. The word collection refuses resident-keys. Each word, and the trace pair, is given at most
 * once. Stores the words in `words_out` only on success. */
static bool scan_cli_read_words(int first, int argc, char **argv, bool units_allowed,
                                bool trace_allowed, bool pre_programming_allowed,
                                bool resident_allowed, bool collection_allowed,
                                struct scan_cli_words *words_out)
{
    struct scan_cli_words words = {false, false, false, NULL, false, false, false};
    for (int index = first; index < argc; ++index) {
        if (strcmp(argv[index], "retry") == 0 && !words.retry) {
            words.retry = true;
        } else if (strcmp(argv[index], "preload") == 0 && !words.preload) {
            words.preload = true;
        } else if (units_allowed && strcmp(argv[index], "units") == 0 && !words.units) {
            words.units = true;
        } else if (pre_programming_allowed && strcmp(argv[index], "pre-programming-nor") == 0 &&
                   !words.pre_programming) {
            words.pre_programming = true;
        } else if (trace_allowed && strcmp(argv[index], "trace") == 0 && words.trace_path == NULL &&
                   scan_cli_take_trace_pair(argc, argv, &index, &words.trace_path)) {
            continue;
        } else if (resident_allowed && strcmp(argv[index], "resident-keys") == 0 &&
                   !words.resident) {
            words.resident = true;
        } else if (collection_allowed && strcmp(argv[index], "collection") == 0 &&
                   !words.collection) {
            words.collection = true;
        } else {
            return false;
        }
    }
    if (!scan_cli_words_are_consistent(&words)) {
        return false;
    }
    *words_out = words;
    return true;
}

bool scan_cli_parse_options(int first, int argc, char **argv, bool *retry_out, bool *preload_out,
                            bool *units_out)
{
    struct scan_cli_words words = {false, false, false, NULL, false, false, false};
    if (!scan_cli_read_words(first, argc, argv, units_out != NULL, false, false, false, false,
                             &words)) {
        return false;
    }
    *retry_out = words.retry;
    *preload_out = words.preload;
    if (units_out != NULL) {
        *units_out = words.units;
    }
    return true;
}

bool scan_cli_parse_campaign_options(int first, int argc, char **argv, bool *retry_out,
                                     bool *preload_out, bool *pre_programming_out)
{
    struct scan_cli_words words = {false, false, false, NULL, false, false, false};
    if (!scan_cli_read_words(first, argc, argv, false, false, true, false, false, &words)) {
        return false;
    }
    *retry_out = words.retry;
    *preload_out = words.preload;
    *pre_programming_out = words.pre_programming;
    return true;
}

bool scan_cli_parse_traced_options(int first, int argc, char **argv, bool *retry_out,
                                   bool *preload_out, const char **trace_path_out)
{
    struct scan_cli_words words = {false, false, false, NULL, false, false, false};
    if (!scan_cli_read_words(first, argc, argv, false, true, false, false, false, &words)) {
        return false;
    }
    *retry_out = words.retry;
    *preload_out = words.preload;
    *trace_path_out = words.trace_path;
    return true;
}

bool scan_cli_parse_resident_campaign_options(int first, int argc, char **argv, bool *retry_out,
                                              bool *preload_out, bool *pre_programming_out,
                                              bool *resident_out)
{
    struct scan_cli_words words = {false, false, false, NULL, false, false, false};
    if (!scan_cli_read_words(first, argc, argv, false, false, true, true, false, &words)) {
        return false;
    }
    *retry_out = words.retry;
    *preload_out = words.preload;
    *pre_programming_out = words.pre_programming;
    *resident_out = words.resident;
    return true;
}

bool scan_cli_parse_exploration_options(int first, int argc, char **argv, bool *retry_out,
                                        bool *preload_out, bool *units_out, bool *resident_out,
                                        bool *collection_out)
{
    struct scan_cli_words words = {false, false, false, NULL, false, false, false};
    if (!scan_cli_read_words(first, argc, argv, true, false, false, true, true, &words)) {
        return false;
    }
    *retry_out = words.retry;
    *preload_out = words.preload;
    *units_out = words.units;
    *resident_out = words.resident;
    *collection_out = words.collection;
    return true;
}

bool scan_cli_parse_resident_traced_campaign_options(int first, int argc, char **argv,
                                                     bool *retry_out, bool *preload_out,
                                                     const char **trace_path_out,
                                                     bool *pre_programming_out, bool *resident_out)
{
    struct scan_cli_words words = {false, false, false, NULL, false, false, false};
    if (!scan_cli_read_words(first, argc, argv, false, true, true, true, false, &words)) {
        return false;
    }
    *retry_out = words.retry;
    *preload_out = words.preload;
    *trace_path_out = words.trace_path;
    *pre_programming_out = words.pre_programming;
    *resident_out = words.resident;
    return true;
}

bool scan_cli_parse_traced_campaign_options(int first, int argc, char **argv, bool *retry_out,
                                            bool *preload_out, const char **trace_path_out,
                                            bool *pre_programming_out)
{
    struct scan_cli_words words = {false, false, false, NULL, false, false, false};
    if (!scan_cli_read_words(first, argc, argv, false, true, true, false, false, &words)) {
        return false;
    }
    *retry_out = words.retry;
    *preload_out = words.preload;
    *trace_path_out = words.trace_path;
    *pre_programming_out = words.pre_programming;
    return true;
}

static bool scan_cli_parse_fault_model(const char *text, enum scan_fault_model *model_out)
{
    static const struct {
        const char *name;
        enum scan_fault_model model;
    } names[] = {{"clean_cut", SCAN_FAULT_CLEAN_CUT},
                 {"torn_program", SCAN_FAULT_TORN_PROGRAM},
                 {"torn_erase", SCAN_FAULT_TORN_ERASE},
                 {"weak_sector", SCAN_FAULT_WEAK_SECTOR}};
    for (size_t index = 0U; index < sizeof(names) / sizeof(names[0]); ++index) {
        if (strcmp(text, names[index].name) == 0) {
            *model_out = names[index].model;
            return true;
        }
    }
    return false;
}

/* Reads the seven words of an exploration into `request_out`, as
 * scan_cli_parse_exploration_request describes, and leaves the words before a refused one in it. */
static bool parse_exploration_words(char **arguments,
                                    struct scan_cli_exploration_request *request_out)
{
    request_out->target = scan_cli_find_target(arguments[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(arguments[2]);
    if (request_out->target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", arguments[1], arguments[2]);
        return false;
    }
    request_out->config = (struct scan_config){.flash_geometry = *geometry};
    request_out->output_path = arguments[3];
    if (!scan_cli_parse_uint64(arguments[4], &request_out->config.workload_seed)) {
        scan_cli_diagnose("Invalid seed: %s\n", arguments[4]);
        return false;
    }
    if (!scan_cli_parse_uint32(arguments[5], &request_out->limits.max_value_changes)) {
        scan_cli_diagnose("Invalid max value changes: %s\n", arguments[5]);
        return false;
    }
    if (!scan_cli_parse_uint64(arguments[6], &request_out->limits.max_runs_per_case) ||
        request_out->limits.max_runs_per_case == 0U) {
        scan_cli_diagnose("Invalid max runs per case, expected a positive integer: %s\n",
                          arguments[6]);
        return false;
    }
    if (!scan_cli_parse_switch(arguments[7], &request_out->limits.prune_states)) {
        scan_cli_diagnose("Invalid pruning switch, expected on or off: %s\n", arguments[7]);
        return false;
    }
    return true;
}

bool scan_cli_parse_exploration_request(char **arguments,
                                        struct scan_cli_exploration_request *request_out)
{
    *request_out = (struct scan_cli_exploration_request){0};
    if (!parse_exploration_words(arguments, request_out)) {
        *request_out = (struct scan_cli_exploration_request){0};
        return false;
    }
    return true;
}

bool scan_cli_parse_replay_request(char **arguments, struct scan_cli_replay_request *request_out)
{
    request_out->choices = NULL;
    request_out->choice_count = 0U;
    request_out->target = scan_cli_find_target(arguments[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(arguments[2]);
    if (request_out->target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", arguments[1], arguments[2]);
        return false;
    }
    request_out->config = (struct scan_config){.flash_geometry = *geometry};
    if (!scan_cli_parse_uint64(arguments[3], &request_out->config.workload_seed)) {
        scan_cli_diagnose("Invalid seed: %s\n", arguments[3]);
        return false;
    }
    if (!scan_cli_parse_fault_model(arguments[4], &request_out->fault_model)) {
        scan_cli_diagnose("Unknown fault model, expected clean_cut, torn_program, torn_erase or "
                          "weak_sector: %s\n",
                          arguments[4]);
        return false;
    }
    if (!scan_cli_parse_uint64(arguments[5], &request_out->cut_index)) {
        scan_cli_diagnose("Invalid cut index: %s\n", arguments[5]);
        return false;
    }
    if (!scan_cli_parse_choice_argument(arguments[6], &request_out->choices,
                                        &request_out->choice_count)) {
        scan_cli_diagnose("Invalid choice sequence: %s\n", arguments[6]);
        return false;
    }
    return true;
}

void scan_cli_diagnose(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    if (vfprintf(stderr, format, arguments) < 0) {
        perror("could not write a diagnostic");
    }
    va_end(arguments);
}
