#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <double_read/double_read.h>
#include <double_read/record.h>
#include <double_read_scan/campaign.h>
#include <explore/explore.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

/* The prefix of the optional word that lists the cuts to explore. */
#define CUTS_WORD_PREFIX "cuts="

/* The optional words of the command line: retry, preload, units and runs, each at most once, and
 * the cuts to explore in `cut_indices`, which NULL with a count of 0 leaves to every program
 * operation. */
struct explore_options {
    bool retry;
    bool preload;
    bool units;
    bool run_results;
    uint64_t *cut_indices;
    size_t cut_count;
};

/* Prints the summary line to standard output. Returns false when the line cannot be written. */
static bool print_summary(const struct double_read_scan_summary *summary)
{
    if (printf("records=%" PRIu64 " runs=%" PRIu64 " pruned_runs=%" PRIu64
               " violating_runs=%" PRIu64 " sites=%" PRIu64,
               summary->record_count, summary->run_count, summary->pruned_run_count,
               summary->violating_run_count, summary->site_count) < 0) {
        return false;
    }
    for (unsigned int kind = 0U; kind < DOUBLE_READ_EVENT_KIND_COUNT; ++kind) {
        if (printf(" %s=%" PRIu64, double_read_event_name((enum double_read_event_kind)kind),
                   summary->events[kind]) < 0) {
            return false;
        }
    }
    const int not_reached_line =
        summary->preload_not_reached ? printf("\npreload_not_reached=1") : 0;
    return not_reached_line >= 0 && printf("\n") >= 0;
}

/* Stores in `*cuts_out` the comma-separated decimal cuts of `text`, and their count in
 * `*count_out`. Returns false, storing nothing, for an empty item, a value that is not
 * decimal or does not fit, and for an allocation failure. */
static bool parse_cut_list(const char *text, uint64_t **cuts_out, size_t *count_out)
{
    size_t count = 1U;
    for (const char *cursor = text; *cursor != '\0'; ++cursor) {
        if (*cursor == ',') {
            ++count;
        }
    }
    uint64_t *cuts = malloc(count * sizeof(*cuts));
    if (cuts == NULL) {
        return false;
    }
    const char *cursor = text;
    for (size_t index = 0U; index < count; ++index) {
        char *end = NULL;
        if (*cursor < '0' || *cursor > '9') {
            free(cuts);
            return false;
        }
        errno = 0;
        const unsigned long long value = strtoull(cursor, &end, 10);
        const bool separator = *end == ',';
        const bool last = index + 1U == count;
        if (errno == ERANGE || (separator == last) || (!separator && *end != '\0')) {
            free(cuts);
            return false;
        }
        cuts[index] = (uint64_t)value;
        cursor = separator ? end + 1 : end;
    }
    *cuts_out = cuts;
    *count_out = count;
    return true;
}

/* Reads the optional words from `first` on into `options`. Returns false, after a diagnostic, for a
 * word that is not one of the optional words, a repeated word, and a cut list that does not parse.
 */
static bool parse_option_words(int first, int argc, char **argv, struct explore_options *options)
{
    const size_t prefix_length = strlen(CUTS_WORD_PREFIX);
    for (int index = first; index < argc; ++index) {
        const char *word = argv[index];
        if (strcmp(word, "retry") == 0 && !options->retry) {
            options->retry = true;
        } else if (strcmp(word, "preload") == 0 && !options->preload) {
            options->preload = true;
        } else if (strcmp(word, "units") == 0 && !options->units) {
            options->units = true;
        } else if (strcmp(word, "runs") == 0 && !options->run_results) {
            options->run_results = true;
        } else if (strncmp(word, CUTS_WORD_PREFIX, prefix_length) == 0 &&
                   options->cut_indices == NULL &&
                   parse_cut_list(word + prefix_length, &options->cut_indices,
                                  &options->cut_count)) {
            continue;
        } else {
            scan_cli_diagnose("Invalid optional word: expected retry, preload, units, runs or "
                              "cuts=<cut,...>, each at most once, and the cuts decimal\n");
            return false;
        }
    }
    return true;
}

/* Runs the campaign of `request` with `options` into its output file and stores its totals in
 * `summary_out`. Returns false, after a diagnostic, when the campaign fails or the output cannot be
 * opened, written or closed. */
static bool explore_into_file(const struct scan_cli_exploration_request *request,
                              const struct double_read_scan_options *options,
                              struct double_read_scan_summary *summary_out)
{
    FILE *output = fopen(request->output_path, "wb");
    if (output == NULL) {
        perror("Could not open the output file");
        return false;
    }
    const enum double_read_status status = double_read_scan_run_campaign_with_options(
        request->target, &request->config, &request->limits, options, output, summary_out);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != DOUBLE_READ_STATUS_OK || flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Double-read exploration failed (status=%d, flush=%d, close=%d)\n",
                          status, flush_status, close_status);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 8) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <output.jsonl> <seed> "
                          "<max value changes> <max runs per case> <on|off pruning> "
                          "[retry] [preload] [units] [runs] [cuts=<cut,...>]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    struct explore_options options = {false, false, false, false, NULL, 0U};
    if (!parse_option_words(8, argc, argv, &options)) {
        free(options.cut_indices);
        return EXIT_FAILURE;
    }
    struct scan_cli_exploration_request request;
    if (!scan_cli_parse_exploration_request(argv, &request)) {
        free(options.cut_indices);
        return EXIT_FAILURE;
    }
    request.config.retry_interrupted_update = options.retry;
    request.config.preload_before_update = options.preload;
    request.config.choose_completed_units = options.units;
    const struct double_read_scan_options campaign_options = {
        options.run_results, options.cut_indices, options.cut_count};
    struct double_read_scan_summary summary = {0};
    const bool explored = explore_into_file(&request, &campaign_options, &summary);
    free(options.cut_indices);
    if (!explored || !print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
