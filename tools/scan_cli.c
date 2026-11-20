#include "scan_cli.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ctype.h>
#include <easyflash_kv/scan_target.h>
#include <esp_idf_nvs_kv/scan_target.h>
#include <flashdb_kv/scan_target.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/board.h>
#include <levelx_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <spiffs_kv/scan_target.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zephyr_settings_kv/scan_target.h>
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
    if (strcmp(library_name, "littlefs_cross_pair") == 0) {
        return littlefs_cross_pair_scan_target();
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
    if (strcmp(library_name, "zephyr_settings") == 0) {
        return zephyr_settings_scan_target();
    }
    if (strcmp(library_name, "zms") == 0) {
        return zms_scan_target();
    }
    if (strcmp(library_name, "esp_idf_nvs") == 0) {
        return esp_idf_nvs_scan_target();
    }
    if (strcmp(library_name, "levelx") == 0) {
        return levelx_scan_target();
    }
    if (strcmp(library_name, "easyflash") == 0) {
        return easyflash_scan_target();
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

/* The prefix of the optional last argument of a tool that gives the range of cut operations. */
#define SCAN_CLI_CUTS_PREFIX "cuts="

/* The longest text that holds the first number of a cut range. */
#define SCAN_CLI_CUT_NUMBER_CAPACITY 32U

bool scan_cli_take_cut_range(int argc, char **argv, int first_optional, int *positional_out,
                             uint64_t *first_out, uint64_t *last_out)
{
    const size_t prefix_length = strlen(SCAN_CLI_CUTS_PREFIX);
    if (argc - 1 >= first_optional &&
        strncmp(argv[argc - 1], SCAN_CLI_CUTS_PREFIX, prefix_length) == 0) {
        const char *range = argv[argc - 1] + prefix_length;
        const char *dash = strchr(range, '-');
        if (dash == NULL || (size_t)(dash - range) >= SCAN_CLI_CUT_NUMBER_CAPACITY) {
            return false;
        }
        char first_text[SCAN_CLI_CUT_NUMBER_CAPACITY] = {0};
        memcpy(first_text, range, (size_t)(dash - range));
        uint64_t first = 0U;
        uint64_t last = 0U;
        if (!scan_cli_parse_uint64(first_text, &first) || !scan_cli_parse_uint64(dash + 1, &last) ||
            first == 0U || first > last) {
            return false;
        }
        *positional_out = argc - 1;
        *first_out = first;
        *last_out = last;
        return true;
    }
    *positional_out = argc;
    *first_out = 0U;
    *last_out = 0U;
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

/* The optional words that a parser reads. */
struct scan_cli_words {
    bool retry;
    bool preload;
    bool units;
    const char *trace_path;
    bool pre_programming;
    bool resident;
    bool collection;
    bool settle;
    bool hold_reads;
    uint32_t mixed_bytes;
    uint32_t erase_deviations;
    bool erase_deviations_given;
    bool erase_cut;
    struct scan_cli_byte_range byte_range;
};

/* The words that a parser reads beyond retry and preload. `switches` admits the words of an
 * exploration that set the device of a deferred case: settle, hold-reads, mixed-bytes and
 * erase-deviations. */
struct scan_cli_word_set {
    bool units;
    bool trace;
    bool pre_programming;
    bool resident;
    bool collection;
    bool switches;
    bool erase_cut;
    bool byte_range;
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

/* Takes the 32-bit number after the word at `*index_inout`, and moves the index to it. Returns
 * false, leaving the index and the output unchanged, when the number is missing or is not a 32-bit
 * integer, and when it is zero and `allow_zero` is false. */
static bool scan_cli_take_bound_pair(int argc, char **argv, int *index_inout, uint32_t *bound_out,
                                     bool allow_zero)
{
    const int number_index = *index_inout + 1;
    uint32_t bound = 0U;
    if (number_index >= argc || !scan_cli_parse_uint32(argv[number_index], &bound) ||
        (bound == 0U && !allow_zero)) {
        return false;
    }
    *bound_out = bound;
    *index_inout = number_index;
    return true;
}

/* Takes the bound word at `*index_inout`, mixed-bytes or erase-deviations, with its number, when
 * the word has not been given yet. Returns false, leaving the index and the words unchanged,
 * otherwise. */
static bool scan_cli_take_bound_word(int argc, char **argv, int *index_inout,
                                     struct scan_cli_words *words)
{
    if (strcmp(argv[*index_inout], "mixed-bytes") == 0 && words->mixed_bytes == 0U) {
        return scan_cli_take_bound_pair(argc, argv, index_inout, &words->mixed_bytes, false);
    }
    if (strcmp(argv[*index_inout], "erase-deviations") == 0 && !words->erase_deviations_given) {
        if (!scan_cli_take_bound_pair(argc, argv, index_inout, &words->erase_deviations, true)) {
            return false;
        }
        words->erase_deviations_given = true;
        return true;
    }
    return false;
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

/* Takes the word `word` when `allowed` admits it and the word has not been given yet, and sets its
 * flag. Returns false otherwise. */
static bool scan_cli_take_flag_word(const char *word, const struct scan_cli_word_set *allowed,
                                    struct scan_cli_words *words)
{
    if (strcmp(word, "retry") == 0 && !words->retry) {
        words->retry = true;
        return true;
    }
    if (strcmp(word, "preload") == 0 && !words->preload) {
        words->preload = true;
        return true;
    }
    if (allowed->units && strcmp(word, "units") == 0 && !words->units) {
        words->units = true;
        return true;
    }
    if (allowed->pre_programming && strcmp(word, "pre-programming-nor") == 0 &&
        !words->pre_programming) {
        words->pre_programming = true;
        return true;
    }
    if (allowed->resident && strcmp(word, "resident-keys") == 0 && !words->resident) {
        words->resident = true;
        return true;
    }
    if (allowed->collection && strcmp(word, "collection") == 0 && !words->collection) {
        words->collection = true;
        return true;
    }
    if (allowed->erase_cut && strcmp(word, "erase") == 0 && !words->erase_cut) {
        words->erase_cut = true;
        return true;
    }
    return false;
}

/* Takes the trace word at `*index_inout`, with its path, when `allowed` admits the trace pair and
 * no trace has been given. Returns false, leaving the index and the words unchanged, otherwise. */
static bool scan_cli_take_trace_word(int argc, char **argv, int *index_inout,
                                     const struct scan_cli_word_set *allowed,
                                     struct scan_cli_words *words)
{
    return allowed->trace && strcmp(argv[*index_inout], "trace") == 0 &&
           words->trace_path == NULL &&
           scan_cli_take_trace_pair(argc, argv, index_inout, &words->trace_path);
}

/* Takes the switch word at `*index_inout` when `allowed` admits the switches of an exploration and
 * the word has not been given yet: settle, hold-reads, or a bound word with its number. Returns
 * false, leaving the index and the words unchanged, otherwise. */
static bool scan_cli_take_switch_word(int argc, char **argv, int *index_inout,
                                      const struct scan_cli_word_set *allowed,
                                      struct scan_cli_words *words)
{
    if (!allowed->switches) {
        return false;
    }
    if (strcmp(argv[*index_inout], "settle") == 0 && !words->settle) {
        words->settle = true;
        return true;
    }
    if (strcmp(argv[*index_inout], "hold-reads") == 0 && !words->hold_reads) {
        words->hold_reads = true;
        return true;
    }
    return scan_cli_take_bound_word(argc, argv, index_inout, words);
}

/* Takes the word `bytes` at `*index_inout` with its address and its length, when `allowed` admits
 * the byte range and the word has not been given yet. A length of zero is refused. Returns false,
 * leaving the index and the words unchanged, otherwise. */
static bool scan_cli_take_byte_range_word(int argc, char **argv, int *index_inout,
                                          const struct scan_cli_word_set *allowed,
                                          struct scan_cli_words *words)
{
    const int address_index = *index_inout + 1;
    const int length_index = *index_inout + 2;
    uint64_t address_bytes = 0U;
    uint64_t length_bytes = 0U;
    if (!allowed->byte_range || words->byte_range.given ||
        strcmp(argv[*index_inout], "bytes") != 0 || length_index >= argc ||
        !scan_cli_parse_uint64(argv[address_index], &address_bytes) ||
        !scan_cli_parse_uint64(argv[length_index], &length_bytes) || length_bytes == 0U) {
        return false;
    }
    words->byte_range = (struct scan_cli_byte_range){
        .given = true, .address_bytes = address_bytes, .length_bytes = length_bytes};
    *index_inout = length_index;
    return true;
}

/* Reads the words from index `first` to `argc` - 1. A word beyond retry and preload is read only
 * when `allowed` admits it. Each word, and the trace pair, is given at most once, and each bound
 * word takes the number after it. Stores the words in `words_out` only on success. */
static bool scan_cli_read_words(int first, int argc, char **argv,
                                const struct scan_cli_word_set *allowed,
                                struct scan_cli_words *words_out)
{
    struct scan_cli_words words = {0};
    for (int index = first; index < argc; ++index) {
        const bool taken = scan_cli_take_flag_word(argv[index], allowed, &words) ||
                           scan_cli_take_trace_word(argc, argv, &index, allowed, &words) ||
                           scan_cli_take_switch_word(argc, argv, &index, allowed, &words) ||
                           scan_cli_take_byte_range_word(argc, argv, &index, allowed, &words);
        if (!taken) {
            return false;
        }
    }
    if (!scan_cli_words_are_consistent(&words)) {
        return false;
    }
    if (words.erase_deviations_given && words.erase_deviations == 0U && !words.erase_cut) {
        return false;
    }
    *words_out = words;
    return true;
}

bool scan_cli_parse_options(int first, int argc, char **argv, bool *retry_out, bool *preload_out,
                            bool *units_out)
{
    const struct scan_cli_word_set allowed = {.units = units_out != NULL};
    struct scan_cli_words words = {0};
    if (!scan_cli_read_words(first, argc, argv, &allowed, &words)) {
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
    const struct scan_cli_word_set allowed = {.pre_programming = true};
    struct scan_cli_words words = {0};
    if (!scan_cli_read_words(first, argc, argv, &allowed, &words)) {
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
    const struct scan_cli_word_set allowed = {.trace = true};
    struct scan_cli_words words = {0};
    if (!scan_cli_read_words(first, argc, argv, &allowed, &words)) {
        return false;
    }
    *retry_out = words.retry;
    *preload_out = words.preload;
    *trace_path_out = words.trace_path;
    return true;
}

void scan_cli_config_from_result_line(const struct fsim_geometry *geometry,
                                      const struct explore_result_line *fields,
                                      struct scan_config *config_out)
{
    *config_out = (struct scan_config){
        .flash_geometry = *geometry,
        .workload_seed = fields->workload_seed,
        .retry_interrupted_update = fields->retry_interrupted_update,
        .preload_before_update = fields->preload_before_update,
        .choose_completed_units = fields->choose_completed_units,
        .resident_keys = fields->resident_keys,
        .preload_collection = fields->preload_collection,
        .program_settles_unstable_bits = fields->limits.program_settles_unstable_bits,
        .max_mixed_bytes = fields->limits.max_mixed_bytes,
        .max_erase_deviations = fields->limits.max_erase_deviations,
        .hold_reads_until_released = fields->limits.hold_reads_until_released,
    };
}

void scan_cli_apply_exploration_limits(const struct scan_cli_exploration_words *words,
                                       struct explore_limits *limits)
{
    limits->program_settles_unstable_bits = words->settle;
    limits->max_mixed_bytes = words->mixed_bytes;
    limits->max_erase_deviations = words->erase_deviations;
    limits->hold_reads_until_released = words->hold_reads;
}

bool scan_cli_parse_resident_campaign_options(int first, int argc, char **argv, bool *retry_out,
                                              bool *preload_out, bool *pre_programming_out,
                                              bool *resident_out)
{
    const struct scan_cli_word_set allowed = {.pre_programming = true, .resident = true};
    struct scan_cli_words words = {0};
    if (!scan_cli_read_words(first, argc, argv, &allowed, &words)) {
        return false;
    }
    *retry_out = words.retry;
    *preload_out = words.preload;
    *pre_programming_out = words.pre_programming;
    *resident_out = words.resident;
    return true;
}

/* Parses the optional words of a scan campaign tool: the words of
 * scan_cli_parse_resident_campaign_options, and the words units and collection. */
bool scan_cli_parse_scan_campaign_options(int first, int argc, char **argv,
                                          struct scan_cli_campaign_words *words_out)
{
    const struct scan_cli_word_set allowed = {
        .units = true, .pre_programming = true, .resident = true, .collection = true};
    struct scan_cli_words words = {0};
    if (!scan_cli_read_words(first, argc, argv, &allowed, &words)) {
        return false;
    }
    words_out->retry = words.retry;
    words_out->preload = words.preload;
    words_out->pre_programming = words.pre_programming;
    words_out->resident = words.resident;
    words_out->units = words.units;
    words_out->collection = words.collection;
    return true;
}

/* Sets the flags of `config` from the campaign words: each flag takes the value of its word, and an
 * absent word clears it. */
void scan_cli_apply_campaign_words(const struct scan_cli_campaign_words *words,
                                   struct scan_config *config)
{
    config->retry_interrupted_update = words->retry;
    config->preload_before_update = words->preload;
    config->erase_starts_with_pre_program = words->pre_programming;
    config->resident_keys = words->resident;
    config->choose_completed_units = words->units;
    config->preload_collection = words->collection;
}

bool scan_cli_parse_exploration_words(int first, int argc, char **argv,
                                      struct scan_cli_exploration_words *words_out)
{
    const struct scan_cli_word_set allowed = {
        .units = true, .resident = true, .collection = true, .switches = true, .erase_cut = true};
    struct scan_cli_words words = {0};
    if (!scan_cli_read_words(first, argc, argv, &allowed, &words)) {
        return false;
    }
    words_out->retry = words.retry;
    words_out->preload = words.preload;
    words_out->units = words.units;
    words_out->resident = words.resident;
    words_out->collection = words.collection;
    words_out->settle = words.settle;
    words_out->hold_reads = words.hold_reads;
    words_out->mixed_bytes = words.mixed_bytes;
    words_out->erase_deviations = words.erase_deviations;
    words_out->erase_cut = words.erase_cut;
    return true;
}

/* The prefix of a plan word. The text after it is the value of the word. */
static const char plan_word_prefix[] = "plan=";

bool scan_cli_parse_plan_word(const char *text, struct scan_cli_plan_word *word_out)
{
    const size_t prefix_length = sizeof(plan_word_prefix) - 1U;
    if (strncmp(text, plan_word_prefix, prefix_length) != 0) {
        return false;
    }
    const char *value = text + prefix_length;
    if (strcmp(value, "none") == 0) {
        *word_out = (struct scan_cli_plan_word){.reached = false, .filler_put_count = 0U};
        return true;
    }
    if (*value == '\0') {
        return false;
    }
    uint32_t count = 0U;
    for (const char *digit = value; *digit != '\0'; ++digit) {
        if (*digit < '0' || *digit > '9') {
            return false;
        }
        count = count * 10U + (uint32_t)(*digit - '0');
        if (count > SCAN_PRELOAD_MAX_FILLER_PUTS) {
            return false;
        }
    }
    *word_out = (struct scan_cli_plan_word){.reached = true, .filler_put_count = count};
    return true;
}

/* Returns true when `argument` is a plan word, which starts with plan=. */
static bool scan_cli_is_plan_argument(const char *argument)
{
    return strncmp(argument, plan_word_prefix, sizeof(plan_word_prefix) - 1U) == 0;
}

/* Reads the plan word among argv[first] to argv[argc - 1] into `given_out` and `plan_out`. Returns
 * false, and writes nothing, when a second plan word or a malformed one is found. */
static bool scan_cli_read_plan_word(int first, int argc, char **argv, bool *given_out,
                                    struct scan_cli_plan_word *plan_out)
{
    bool given = false;
    struct scan_cli_plan_word plan = {false, 0U};
    for (int index = first; index < argc; ++index) {
        if (!scan_cli_is_plan_argument(argv[index])) {
            continue;
        }
        if (given || !scan_cli_parse_plan_word(argv[index], &plan)) {
            return false;
        }
        given = true;
    }
    *given_out = given;
    *plan_out = plan;
    return true;
}

/* Keeps the arguments among argv[first] to argv[argc - 1] that are not plan words, in their order,
 * and returns the new argument count. */
static int scan_cli_remove_plan_words(int first, int argc, char **argv)
{
    int kept = first;
    for (int index = first; index < argc; ++index) {
        if (!scan_cli_is_plan_argument(argv[index])) {
            argv[kept] = argv[index];
            ++kept;
        }
    }
    return kept;
}

bool scan_cli_take_plan_word(int first, int *argc_inout, char **argv, bool *given_out,
                             struct scan_cli_plan_word *plan_out)
{
    bool given = false;
    struct scan_cli_plan_word plan = {false, 0U};
    if (!scan_cli_read_plan_word(first, *argc_inout, argv, &given, &plan)) {
        return false;
    }
    *argc_inout = scan_cli_remove_plan_words(first, *argc_inout, argv);
    *given_out = given;
    *plan_out = plan;
    return true;
}

static const char progress_word_prefix[] = "progress=";
static const char status_word_prefix[] = "status=";

/* Returns true when `argument` starts with `prefix`, which ends with an equals sign. */
static bool scan_cli_has_prefix(const char *argument, const char *prefix)
{
    return strncmp(argument, prefix, strlen(prefix)) == 0;
}

/* Reads the path of the word with `prefix` among argv[first] to argv[argc - 1] into `path_out`,
 * which gets NULL when there is no such word. Returns false, and writes nothing, when a second
 * such word or one with an empty path is found. */
static bool scan_cli_read_path_word(const char *prefix, int first, int argc, char **argv,
                                    const char **path_out)
{
    const char *path = NULL;
    for (int index = first; index < argc; ++index) {
        if (!scan_cli_has_prefix(argv[index], prefix)) {
            continue;
        }
        const char *value = argv[index] + strlen(prefix);
        if (path != NULL || *value == '\0') {
            return false;
        }
        path = value;
    }
    *path_out = path;
    return true;
}

/* Takes the word with `prefix` out of argv[first] to argv[*argc_inout - 1] and gives its path, as
 * scan_cli_take_progress_word describes for its word. */
static bool scan_cli_take_path_word(const char *prefix, int first, int *argc_inout, char **argv,
                                    const char **path_out)
{
    const char *path = NULL;
    if (!scan_cli_read_path_word(prefix, first, *argc_inout, argv, &path)) {
        return false;
    }
    int kept = first;
    for (int index = first; index < *argc_inout; ++index) {
        if (!scan_cli_has_prefix(argv[index], prefix)) {
            argv[kept] = argv[index];
            ++kept;
        }
    }
    *argc_inout = kept;
    *path_out = path;
    return true;
}

bool scan_cli_take_progress_word(int first, int *argc_inout, char **argv, const char **path_out)
{
    return scan_cli_take_path_word(progress_word_prefix, first, argc_inout, argv, path_out);
}

bool scan_cli_take_status_word(int first, int *argc_inout, char **argv, const char **path_out)
{
    return scan_cli_take_path_word(status_word_prefix, first, argc_inout, argv, path_out);
}

void scan_cli_apply_exploration_words(const struct scan_cli_exploration_words *words,
                                      struct scan_config *config)
{
    config->retry_interrupted_update = words->retry;
    config->preload_before_update = words->preload;
    config->choose_completed_units = words->units;
    config->resident_keys = words->resident;
    config->preload_collection = words->collection;
    config->program_settles_unstable_bits = words->settle;
    config->max_mixed_bytes = words->mixed_bytes;
    config->max_erase_deviations = words->erase_deviations;
    config->hold_reads_until_released = words->hold_reads;
}

bool scan_cli_parse_replay_campaign_options(int first, int argc, char **argv,
                                            struct scan_cli_campaign_words *words_out,
                                            const char **trace_path_out)
{
    const struct scan_cli_word_set allowed = {.trace = true,
                                              .pre_programming = true,
                                              .resident = true,
                                              .units = true,
                                              .collection = true,
                                              .byte_range = true};
    struct scan_cli_words words = {0};
    if (!scan_cli_read_words(first, argc, argv, &allowed, &words)) {
        return false;
    }
    words_out->retry = words.retry;
    words_out->preload = words.preload;
    words_out->pre_programming = words.pre_programming;
    words_out->resident = words.resident;
    words_out->units = words.units;
    words_out->collection = words.collection;
    words_out->byte_range = words.byte_range;
    *trace_path_out = words.trace_path;
    return true;
}

bool scan_cli_parse_traced_campaign_options(int first, int argc, char **argv, bool *retry_out,
                                            bool *preload_out, const char **trace_path_out,
                                            bool *pre_programming_out)
{
    const struct scan_cli_word_set allowed = {.trace = true, .pre_programming = true};
    struct scan_cli_words words = {0};
    if (!scan_cli_read_words(first, argc, argv, &allowed, &words)) {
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

bool scan_cli_parse_plan_request(int argc, char **argv, struct scan_cli_plan_request *request_out)
{
    const struct scan_target *target = scan_cli_find_target(argv[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(argv[2]);
    if (target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", argv[1], argv[2]);
        return false;
    }
    struct scan_config config = {.flash_geometry = *geometry};
    if (!scan_cli_parse_uint64(argv[3], &config.workload_seed)) {
        scan_cli_diagnose("Invalid seed: %s\n", argv[3]);
        return false;
    }
    struct scan_cli_exploration_words words = {0};
    if (!scan_cli_parse_exploration_words(4, argc, argv, &words)) {
        scan_cli_diagnose(
            "Invalid optional word: expected retry, preload, units, resident-keys, collection "
            "(which needs preload; collection refuses resident-keys), settle, hold-reads, erase, "
            "mixed-bytes <n> (n positive) or erase-deviations <n> (n positive, or zero with "
            "erase), "
            "each at most once\n");
        return false;
    }
    scan_cli_apply_exploration_words(&words, &config);
    request_out->target = target;
    request_out->config = config;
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

bool scan_cli_write_range_bytes(FILE *output, const struct scan_replay_byte_range *range)
{
    if (fprintf(output, "bytes_at_cut address_bytes=%" PRIu64 " length_bytes=%" PRIu64 " hex=",
                range->address_bytes, range->length_bytes) < 0) {
        return false;
    }
    for (uint64_t index = 0U; index < range->length_bytes; ++index) {
        if (fprintf(output, "%02x", range->bytes_out[index]) < 0) {
            return false;
        }
    }
    return fprintf(output, "\n") >= 0;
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
