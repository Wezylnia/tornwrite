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

/* Runs the campaign of `request` into `output`: the erase operations of the update when `erase_cut`
 * is set, and its program operations otherwise. The preload plan is `given_plan` when it is not
 * NULL, and the plan that the campaign searches for otherwise. */
static enum scan_status run_requested_campaign(const struct scan_cli_exploration_request *request,
                                               bool erase_cut,
                                               const struct scan_preload_plan *given_plan,
                                               FILE *output, struct explore_summary *summary_out)
{
    if (given_plan == NULL) {
        return erase_cut ? explore_run_erase_campaign(request->target, &request->config,
                                                      &request->limits, output, summary_out)
                         : explore_run_campaign(request->target, &request->config, &request->limits,
                                                output, summary_out);
    }
    return erase_cut
               ? explore_run_erase_campaign_with_plan(request->target, &request->config, given_plan,
                                                      &request->limits, output, summary_out)
               : explore_run_campaign_with_plan(request->target, &request->config, given_plan,
                                                &request->limits, output, summary_out);
}

/* Explores `request` and writes one record per case to its output file, as run_requested_campaign
 * runs it. Writes the campaign summary to `summary_out`. Returns false, after a diagnostic, when
 * the output cannot be opened, written or closed. */
static bool explore_into_file(const struct scan_cli_exploration_request *request, bool erase_cut,
                              const struct scan_preload_plan *given_plan,
                              struct explore_summary *summary_out)
{
    FILE *output = fopen(request->output_path, "wb");
    if (output == NULL) {
        perror("Could not open exploration output");
        return false;
    }
    const enum scan_status status =
        run_requested_campaign(request, erase_cut, given_plan, output, summary_out);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != SCAN_STATUS_OK || flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Exploration failed (status=%d, flush=%d, close=%d)\n", status,
                          flush_status, close_status);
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
                          "[plan=<filler put count>|plan=none]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    bool plan_given = false;
    struct scan_cli_plan_word plan = {false, 0U};
    if (!scan_cli_take_plan_word(8, &argc, argv, &plan_given, &plan)) {
        scan_cli_diagnose(
            "Invalid plan word: expected plan=<filler put count> with a count of at most "
            "%u, or plan=none, given at most once\n",
            SCAN_PRELOAD_MAX_FILLER_PUTS);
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
    if (plan_given && !words.preload) {
        scan_cli_diagnose("The plan word needs the word preload\n");
        return EXIT_FAILURE;
    }
    struct scan_cli_exploration_request request;
    if (!scan_cli_parse_exploration_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    scan_cli_apply_exploration_words(&words, &request.config);
    scan_cli_apply_exploration_limits(&words, &request.limits);
    const struct scan_preload_plan given_plan = {.reached = plan.reached,
                                                 .filler_put_count = plan.filler_put_count};
    struct explore_summary summary = {0};
    if (!explore_into_file(&request, words.erase_cut, plan_given ? &given_plan : NULL, &summary) ||
        !print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return summary.violating_run_count == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}
