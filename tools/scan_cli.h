#ifndef TOOLS_SCAN_CLI_H
#define TOOLS_SCAN_CLI_H

#include <stdbool.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <scan/target.h>

/* Command-line helpers shared by the scan tools. */

/* Returns the target named by `library_name`, or NULL when no target has that name. */
const struct scan_target *scan_cli_find_target(const char *library_name);

/* Returns the geometry named by `geometry_name`, or NULL when no geometry has that name. */
const struct fsim_geometry *scan_cli_find_geometry(const char *geometry_name);

/* Parses a decimal, octal or hexadecimal unsigned integer that fits in 64 bits. Returns false for
 * a negative sign, trailing text, an empty string, or overflow. */
bool scan_cli_parse_uint64(const char *text, uint64_t *value_out);

/* Writes a diagnostic to standard error. When the text cannot be written, the failure is reported
 * with perror. The caller's exit status is unaffected either way. */
void scan_cli_diagnose(const char *format, ...);

#endif
