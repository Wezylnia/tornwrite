#ifndef TOOLS_SCAN_CLI_H
#define TOOLS_SCAN_CLI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <explore/explore.h>
#include <explore/record.h>
#include <flashsim/flashsim.h>
#include <scan/record.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>

/* Command-line helpers shared by the scan tools. */

/* Returns the target named by `library_name`, or NULL when no target has that name. */
const struct scan_target *scan_cli_find_target(const char *library_name);

/* Returns the geometry named by `geometry_name`, or NULL when no geometry has that name. */
const struct fsim_geometry *scan_cli_find_geometry(const char *geometry_name);

/* The flash that a name describes: its geometry and its profile. */
struct scan_cli_device_spec {
    struct fsim_geometry geometry;
    struct fsim_profile profile;
};

/* Finds the device that `name` describes: a geometry of scan_cli_find_geometry, with the generic
 * profile, or a board of flashsim, with the geometry and the profile of that board. Returns false,
 * leaving `*spec_out` unchanged, when no geometry and no board has that name. */
bool scan_cli_find_device_spec(const char *name, struct scan_cli_device_spec *spec_out);

/* Parses a decimal, octal or hexadecimal unsigned integer that fits in 64 bits and starts with a
 * digit. Returns false, leaving `*value_out` unchanged, for a sign, leading white space, trailing
 * text, an empty string, or overflow. */
bool scan_cli_parse_uint64(const char *text, uint64_t *value_out);

/* Parses a decimal, octal or hexadecimal unsigned integer that fits in 32 bits. Returns false,
 * leaving `*value_out` unchanged, for any text that scan_cli_parse_uint64 refuses or a larger
 * value. */
bool scan_cli_parse_uint32(const char *text, uint32_t *value_out);

/* Parses the switch words "on" and "off". Returns false, leaving `*value_out` unchanged, for any
 * other text. */
bool scan_cli_parse_switch(const char *text, bool *value_out);

/* Takes the optional last argument of a tool, preload=<keys>, which gives the preload key count.
 * `*positional_out` gets the count of arguments without that word, which is `argc` when the word
 * is absent, and `*preload_out` its key count, which is 0 when the word is absent. Only the last
 * argument after the program name is read as the word. Returns false, leaving both outputs
 * unchanged, when the key count is not a number that fits in 32 bits. */
bool scan_cli_take_preload(int argc, char **argv, int *positional_out, uint32_t *preload_out);

/* Reads the optional last argument of a tool that gives the range of cut operations, written
 * `cuts=<first>-<last>`. The word is read only when it is at index `first_optional` or later, so
 * that a tool's positional arguments are never taken for it. `*positional_out` gets the count of
 * arguments without that word, which is `argc` when the word is absent, and `*first_out` and
 * `*last_out` get its bounds, both 0 when the word is absent. The bounds are decimal numbers that
 * fit in 64 bits, and 1 <= first <= last. Returns false, leaving the outputs unchanged, for any
 * other text. */
bool scan_cli_take_cut_range(int argc, char **argv, int first_optional, int *positional_out,
                             uint64_t *first_out, uint64_t *last_out);

/* Parses a choice argument: comma-separated decimal values that each fit in 32 bits, the empty
 * string for the empty sequence, or `@` followed by the path of a file that holds such a sequence.
 * On success, `*values_out` is NULL for the empty sequence and otherwise owned by the caller, who
 * frees it. On failure, `*values_out` is NULL and `*count_out` is zero. */
bool scan_cli_parse_choice_argument(const char *argument, uint32_t **values_out, size_t *count_out);

/* Parses a list of exactly `count` weights: the syntax of scan_cli_parse_choice_argument, with the
 * list of values or `@` and a file path. Returns false, leaving `weights_out` unchanged, for text
 * that scan_cli_parse_choice_argument refuses and for a list of another length. `weights_out` holds
 * `count` values; a `count` of zero accepts only the empty list. */
bool scan_cli_parse_weights(const char *text, uint32_t *weights_out, size_t count);

/* Parses the optional words of a tool: the arguments from index `first` to `argc` - 1. The
 * word "retry" turns the retry on, the word "preload" turns the preload on, and the word "units"
 * makes the deferred cases choose their completed units. A tool that does not take the word
 * "units" passes NULL for `units_out`, and the word is then refused. Each word is given at most
 * once, and the words may come in any order. Sets the outputs only on success, to true for each
 * word that is given and to false otherwise. Returns false, leaving the outputs unchanged, for any
 * other word and for a repeated word. */
bool scan_cli_parse_options(int first, int argc, char **argv, bool *retry_out, bool *preload_out,
                            bool *units_out);

/* Parses the optional words of a tool that writes a trace: the words of scan_cli_parse_options
 * except "units", and the pair "trace <path>", which sets `*trace_path_out` to the path word. The
 * word after "trace" is its path whatever it says, and a path may not be empty. Each word, and the
 * pair, is given at most once, and they may come in any order. Sets the outputs only on success:
 * the options to true for each word that is given and to false otherwise, and the trace path to the
 * given path or to NULL. The path points into `argv`. Returns false, leaving the outputs unchanged,
 * for any other word, a repeated word, a "trace" without a path, and an empty path. */
bool scan_cli_parse_traced_options(int first, int argc, char **argv, bool *retry_out,
                                   bool *preload_out, const char **trace_path_out);

/* Parses the optional words of a tool that runs a scan campaign: the words retry and preload, and
 * pre-programming-nor, which sets `*pre_programming_out`. Each word is given at most once, in any
 * order. Returns false, leaving the outputs unchanged, for any other word and for a repeated word.
 */
bool scan_cli_parse_campaign_options(int first, int argc, char **argv, bool *retry_out,
                                     bool *preload_out, bool *pre_programming_out);

/* A byte range given by the word bytes of a replay: its address and its length, in bytes. `given`
 * is false when the word is absent. */
struct scan_cli_byte_range {
    bool given;
    uint64_t address_bytes;
    uint64_t length_bytes;
};

/* The optional words of a tool that runs a scan campaign: the words of
 * scan_cli_parse_resident_campaign_options, and the words units and collection. The word collection
 * needs the word preload, and it refuses the word resident-keys. Each word is given at most once.
 * The replay parser also reads the word bytes into byte_range; the other parsers refuse it.
 */
struct scan_cli_campaign_words {
    bool retry;
    bool preload;
    bool pre_programming;
    bool resident;
    bool units;
    bool collection;
    struct scan_cli_byte_range byte_range;
};

/* Parses the optional words of a scan campaign tool, from index `first` to `argc` - 1, as
 * struct scan_cli_campaign_words describes. Sets the output only on success, and returns false,
 * leaving it unchanged, for any other word, a repeated word, and a word without the word it needs.
 */
bool scan_cli_parse_scan_campaign_options(int first, int argc, char **argv,
                                          struct scan_cli_campaign_words *words_out);

/* Sets the flags of `config` that the campaign words select: the retry, the preload, the
 * pre-programming erase, the resident keys, the units and the collection. An absent word clears
 * its flag. */
void scan_cli_apply_campaign_words(const struct scan_cli_campaign_words *words,
                                   struct scan_config *config);

/* Parses the optional words of a tool that replays a scan case and writes a trace: the words of
 * scan_cli_parse_campaign_options and the pair "trace <path>", as scan_cli_parse_traced_options
 * reads it. Returns false, leaving the outputs unchanged, for the same refusals. */
bool scan_cli_parse_traced_campaign_options(int first, int argc, char **argv, bool *retry_out,
                                            bool *preload_out, const char **trace_path_out,
                                            bool *pre_programming_out);

/* Parses the optional words of a tool that runs a scan campaign with resident keys: the words of
 * scan_cli_parse_campaign_options and the word "resident-keys", which the word "preload" must
 * accompany. Sets the outputs only on success, and returns false, leaving them unchanged, for a
 * resident word without the preload, for a repeated resident word, and for the refusals of
 * scan_cli_parse_campaign_options. */
bool scan_cli_parse_resident_campaign_options(int first, int argc, char **argv, bool *retry_out,
                                              bool *preload_out, bool *pre_programming_out,
                                              bool *resident_out);

/* The optional words of a tool that explores a scan case, or replays or samples one of its cases:
 * the words retry, preload, units, resident-keys, collection, settle and hold-reads, and the bounds
 * mixed-bytes and erase-deviations, each followed by its positive number. The words resident-keys
 * and collection need the word preload, and the word collection refuses resident-keys, because the
 * collection plan does not measure resident keys. The word pre-programming-nor is refused. The word
 * erase makes the exploration cut the erase operations of the update instead of its program
 * operations; with it, erase-deviations may be zero, which allows the base only. Each word is given
 * at most once. */
struct scan_cli_exploration_words {
    bool retry;
    bool preload;
    bool units;
    bool resident;
    bool collection;
    bool settle;
    bool hold_reads;
    bool erase_cut;
    uint32_t mixed_bytes;
    uint32_t erase_deviations;
};

/* Parses the optional words of an exploration tool, from index `first` to `argc` - 1, as
 * struct scan_cli_exploration_words describes. Sets the outputs only on success, and returns false,
 * leaving them unchanged, for any other word, a repeated word, a word without the word it needs,
 * a bound that is missing or not a 32-bit number, and a zero bound, except erase-deviations with
 * the word erase. */
bool scan_cli_parse_exploration_words(int first, int argc, char **argv,
                                      struct scan_cli_exploration_words *words_out);

/* The preload plan that an exploration takes from its command line: the word plan=<filler put
 * count> gives a reached plan with that count, and the word plan=none gives a plan that is not
 * reached. */
struct scan_cli_plan_word {
    bool reached;
    uint32_t filler_put_count;
};

/* Parses one word that gives an exploration's preload plan, as struct scan_cli_plan_word describes.
 * Returns false, leaving `*word_out` unchanged, for text without the prefix plan=, an empty value,
 * a value that is neither none nor a decimal count, and a count above SCAN_PRELOAD_MAX_FILLER_PUTS.
 */
bool scan_cli_parse_plan_word(const char *text, struct scan_cli_plan_word *word_out);

/* Takes the optional plan word out of the arguments of an exploration tool: every argument from
 * index `first` on that starts with plan=. At most one such word is given. `*argc_inout` gets the
 * count of the arguments without the word, and the other arguments keep their order at the front of
 * `argv`.
 * `*given_out` tells whether the word was given, and `*plan_out` holds its plan when it was.
 * Returns false, leaving the outputs and `argv` unchanged, for a second plan word and for a
 * malformed one. */
bool scan_cli_take_plan_word(int first, int *argc_inout, char **argv, bool *given_out,
                             struct scan_cli_plan_word *plan_out);

/* Takes the optional progress word out of the arguments of an exploration tool: every argument from
 * index `first` on that starts with progress=, whose rest is the path of the progress file. At most
 * one such word is given, and its path is not empty. `*argc_inout` gets the count of the arguments
 * without the word, and the other arguments keep their order at the front of `argv`.
 * `*path_out` points into the word's text, which stays valid as long as the argument strings do,
 * and is NULL when no word was given.
 * Returns false, leaving the outputs and `argv` unchanged, for a second progress word and for one
 * with an empty path. */
bool scan_cli_take_progress_word(int first, int *argc_inout, char **argv, const char **path_out);

/* Takes the optional status word out of the arguments of an exploration tool, as
 * scan_cli_take_progress_word takes the progress word: every argument from index `first` on that
 * starts with status=, whose rest is the path of the status file. At most one such word is given,
 * its path is not empty, and the other words, the progress word among them, stay in their order.
 * Returns false, leaving the outputs and `argv` unchanged, for a second status word and for one
 * with an empty path. */
bool scan_cli_take_status_word(int first, int *argc_inout, char **argv, const char **path_out);

/* Sets the four switches and bounds of `limits` that the words select, and leaves the other bounds
 * of `limits` as they are. */
void scan_cli_apply_exploration_limits(const struct scan_cli_exploration_words *words,
                                       struct explore_limits *limits);

/* Sets the scan configuration of a deferred case from an explore_result line that was read: the
 * geometry given, and the workload seed, the flags and the switches that the line records. */
void scan_cli_config_from_result_line(const struct fsim_geometry *geometry,
                                      const struct explore_result_line *fields,
                                      struct scan_config *config_out);

/* Sets the flags of `config` that the words select: the retry, the preload, the units, the resident
 * keys, the collection and the four switches of a deferred case. */
void scan_cli_apply_exploration_words(const struct scan_cli_exploration_words *words,
                                      struct scan_config *config);

/* Parses the optional words of a tool that replays a scan case and writes a trace: the words of
 * struct scan_cli_campaign_words, as scan_cli_parse_scan_campaign_options reads them, the pair
 * "trace <path>", and the word "bytes" with its address and its length, which sets byte_range. A
 * length of zero is refused. Sets the outputs only on success, and returns false, leaving them
 * unchanged, for the refusals of scan_cli_parse_scan_campaign_options, for a trace word without a
 * path, for a repeated trace or bytes word, and for a bytes word without its two numbers. */
bool scan_cli_parse_replay_campaign_options(int first, int argc, char **argv,
                                            struct scan_cli_campaign_words *words_out,
                                            const char **trace_path_out);

/* The case that a replay tool runs, read from its command line. */
struct scan_cli_replay_request {
    const struct scan_target *target;
    struct scan_config config;
    enum scan_fault_model fault_model;
    uint64_t cut_index;
    uint32_t *choices;
    size_t choice_count;
};

/* Reads the first six words of a replay from `arguments`, whose element 0 is the program name and
 * is skipped: the library (1), the geometry (2), the seed (3), the fault model (4: clean_cut,
 * torn_program, torn_erase or weak_sector), the cut index (5) and the choice argument (6) of
 * scan_cli_parse_choice_argument. The retry and preload switches of `request_out->config` are
 * false. `arguments` holds at least seven elements. On failure a diagnostic that names the word is
 * written to standard error and `request_out->choices` is NULL. On success `request_out->choices`
 * is NULL for the empty sequence and otherwise owned by the caller, who frees it. */
bool scan_cli_parse_replay_request(char **arguments, struct scan_cli_replay_request *request_out);

/* Writes the bytes of a replayed range to `output` on one line: the word bytes_at_cut, the address
 * and the length in decimal, and the stored values in lowercase hexadecimal, then a newline.
 * Returns false when a write fails. */
bool scan_cli_write_range_bytes(FILE *output, const struct scan_replay_byte_range *range);

/* The words of an exploration: the scan target, the flash and workload of the cases, the limits of
 * the exploration and the path of the output file. */
struct scan_cli_exploration_request {
    const struct scan_target *target;
    struct scan_config config;
    struct explore_limits limits;
    const char *output_path;
};

/* Reads the first seven words of an exploration from `arguments`, whose element 0 is the program
 * name and is skipped: the library (1), the geometry (2), the output file (3), the seed (4), the
 * largest number of value changes (5), the run limit per case (6), at least 1, and the pruning
 * switch (7: on or off). `request_out->output_path` points to word 3. The retry, preload and units
 * switches of `request_out->config` are false. `arguments` holds at least eight elements. On
 * failure a diagnostic that names the word is written to standard error and `request_out` is
 * cleared. */
bool scan_cli_parse_exploration_request(char **arguments,
                                        struct scan_cli_exploration_request *request_out);

/* The case that a preload plan search runs: the scan target, and the configuration of the case with
 * the workload seed and the flags that the exploration words select. */
struct scan_cli_plan_request {
    const struct scan_target *target;
    struct scan_config config;
};

/* Reads a preload plan search from `argv`, whose element 0 is the program name and is skipped: the
 * library (1), the geometry (2), the workload seed (3) and the exploration words from index 4 to
 * `argc` - 1, as scan_cli_parse_exploration_words reads them. Sets `request_out` only on success;
 * on failure a diagnostic is written to standard error and `request_out` is unchanged. */
bool scan_cli_parse_plan_request(int argc, char **argv, struct scan_cli_plan_request *request_out);

/* Writes a diagnostic to standard error. When the text cannot be written, the failure is reported
 * with perror. The caller's exit status is unaffected either way. */
void scan_cli_diagnose(const char *format, ...);

#endif
