#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include <explore/explore.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

/* Prints the summary line to standard output. Returns false when the line cannot be written. */
static bool print_summary(const struct explore_summary *summary)
{
    const int printed = printf("records=%" PRIu64 " runs=%" PRIu64 " pruned_runs=%" PRIu64
                               " violating_runs=%" PRIu64 "\n",
                               summary->record_count, summary->run_count, summary->pruned_run_count,
                               summary->violating_run_count);
    const int not_reached_line =
        summary->preload_not_reached ? printf("preload_not_reached=1\n") : 0;
    return printed >= 0 && not_reached_line >= 0;
}

/* The number of runs of one case between two progress lines of the case. */
#define PROGRESS_INTERVAL_RUNS 1000U

/* Flushes and closes `stream`, which may be NULL. Returns 0 when both steps succeed. */
static int close_stream(FILE *stream)
{
    if (stream == NULL) {
        return 0;
    }
    const int flush_status = fflush(stream);
    const int close_status = fclose(stream);
    return flush_status != 0 ? flush_status : close_status;
}

/* Opens the progress file at `path` for writing into `stream_out`, which stays NULL when `path` is
 * NULL. Returns false, after a diagnostic, when the file cannot be opened. */
static bool open_progress_file(const char *path, FILE **stream_out)
{
    *stream_out = NULL;
    if (path == NULL) {
        return true;
    }
    *stream_out = fopen(path, "wb");
    if (*stream_out == NULL) {
        perror("Could not open exploration progress file");
        return false;
    }
    return true;
}

/* The words that the tool takes out of its arguments before it parses the others. */
struct tool_words {
    bool plan_given;
    struct scan_cli_plan_word plan;
    const char *progress_path;
    const char *status_path;
};

/* Explores `request` and writes one record per case to its output file. The campaign explores the
 * erase operations of the update when `erase_cut` is set, and its program operations otherwise. The
 * preload plan is the plan word of `words` when it was given, and the plan that the campaign
 * searches for otherwise. When the progress path of `words` is not NULL, the campaign writes its
 * progress lines to that file, and when the status path is not NULL, it rewrites that file after
 * every run. Writes the campaign summary to `summary_out`. Returns false, after a diagnostic, when
 * a file cannot be opened, written or closed. */
static bool explore_into_file(const struct scan_cli_exploration_request *request, bool erase_cut,
                              const struct tool_words *words, struct explore_summary *summary_out)
{
    FILE *output = fopen(request->output_path, "wb");
    if (output == NULL) {
        perror("Could not open exploration output");
        return false;
    }
    FILE *progress_stream = NULL;
    if (!open_progress_file(words->progress_path, &progress_stream)) {
        (void)fclose(output);
        return false;
    }
    const struct scan_preload_plan given_plan = {.reached = words->plan.reached,
                                                 .filler_put_count = words->plan.filler_put_count};
    const struct explore_progress progress = {.stream = progress_stream,
                                              .interval_runs = PROGRESS_INTERVAL_RUNS,
                                              .status_path = words->status_path};
    const bool reports = progress_stream != NULL || words->status_path != NULL;
    const enum scan_status status = explore_run_campaign_with_progress(
        request->target, &request->config, words->plan_given ? &given_plan : NULL, &request->limits,
        erase_cut, reports ? &progress : NULL, output, summary_out);
    const int output_status = close_stream(output);
    const int progress_status = close_stream(progress_stream);
    if (status != SCAN_STATUS_OK || output_status != 0 || progress_status != 0) {
        scan_cli_diagnose("Exploration failed (status=%d, output=%d, progress=%d)\n", status,
                          output_status, progress_status);
        return false;
    }
    return true;
}

/* Takes the plan word, the progress word and the status word out of the arguments from index 8 on.
 * Returns false, after a diagnostic, when a word is malformed or given twice. */
static bool take_tool_words(int *argc, char **argv, struct tool_words *words_out)
{
    if (!scan_cli_take_plan_word(8, argc, argv, &words_out->plan_given, &words_out->plan)) {
        scan_cli_diagnose(
            "Invalid plan word: expected plan=<filler put count> with a count of at most "
            "%u, or plan=none, given at most once\n",
            SCAN_PRELOAD_MAX_FILLER_PUTS);
        return false;
    }
    if (!scan_cli_take_progress_word(8, argc, argv, &words_out->progress_path)) {
        scan_cli_diagnose(
            "Invalid progress word: expected progress=<file> with a file name, given at most "
            "once\n");
        return false;
    }
    if (!scan_cli_take_status_word(8, argc, argv, &words_out->status_path)) {
        scan_cli_diagnose(
            "Invalid status word: expected status=<file> with a file name, given at most once\n");
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 8) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <output.jsonl> <seed> "
                          "<max value changes> <max runs per case> <on|off pruning> "
                          "[retry] [preload] [units] [resident-keys] [collection] [settle] "
                          "[hold-reads] [erase] [mixed-bytes <n>] [erase-deviations <n>] "
                          "[plan=<filler put count>|plan=none] [progress=<file>] [status=<file>]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    struct tool_words tool_words = {false, {false, 0U}, NULL, NULL};
    if (!take_tool_words(&argc, argv, &tool_words)) {
        return EXIT_FAILURE;
    }
    struct scan_cli_exploration_words words = {0};
    if (!scan_cli_parse_exploration_words(8, argc, argv, &words)) {
        scan_cli_diagnose(
            "Invalid optional word: expected retry, preload, units, resident-keys, collection "
            "(which needs preload; collection refuses resident-keys), settle, hold-reads, erase, "
            "mixed-bytes <n> (n positive) or erase-deviations <n> (n positive, or zero with "
            "erase), "
            "each at most once\n");
        return EXIT_FAILURE;
    }
    if (tool_words.plan_given && !words.preload) {
        scan_cli_diagnose("The plan word needs the word preload\n");
        return EXIT_FAILURE;
    }
    struct scan_cli_exploration_request request;
    if (!scan_cli_parse_exploration_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    scan_cli_apply_exploration_words(&words, &request.config);
    scan_cli_apply_exploration_limits(&words, &request.limits);
    struct explore_summary summary = {0};
    if (!explore_into_file(&request, words.erase_cut, &tool_words, &summary) ||
        !print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return summary.violating_run_count == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}
