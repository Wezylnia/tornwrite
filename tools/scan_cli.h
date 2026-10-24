#ifndef TOOLS_SCAN_CLI_H
#define TOOLS_SCAN_CLI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <scan/target.h>

/* Command-line helpers shared by the scan tools. */

/* Returns the target named by `library_name`, or NULL when no target has that name. */
const struct scan_target *scan_cli_find_target(const char *library_name);

/* Returns the geometry named by `geometry_name`, or NULL when no geometry has that name. */
const struct fsim_geometry *scan_cli_find_geometry(const char *geometry_name);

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

/* Parses a choice argument: comma-separated decimal values that each fit in 32 bits, the empty
 * string for the empty sequence, or `@` followed by the path of a file that holds such a sequence.
 * On success, `*values_out` is NULL for the empty sequence and otherwise owned by the caller, who
 * frees it. On failure, `*values_out` is NULL and `*count_out` is zero. */
bool scan_cli_parse_choice_argument(const char *argument, uint32_t **values_out, size_t *count_out);

/* Parses the optional words of a tool: the arguments from index `first` to `argc` - 1. The
 * word "retry" turns the retry on, the word "preload" turns the preload on, and the word "units"
 * makes the deferred cases choose their completed units. A tool that does not take the word
 * "units" passes NULL for `units_out`, and the word is then refused. Each word is given at most
 * once, and the words may come in any order. Sets the outputs only on success, to true for each
 * word that is given and to false otherwise. Returns false, leaving the outputs unchanged, for any
 * other word and for a repeated word. */
bool scan_cli_parse_options(int first, int argc, char **argv, bool *retry_out, bool *preload_out,
                            bool *units_out);

/* Writes a diagnostic to standard error. When the text cannot be written, the failure is reported
 * with perror. The caller's exit status is unaffected either way. */
void scan_cli_diagnose(const char *format, ...);

#endif
