#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/record.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <shrink/shrink.h>

#include "scan_cli.h"

/* Learns the rule of the case that `scan_case` and the full sequence describe. Writes a diagnostic
 * and returns NULL when the case cannot run, when its sequence is too short for it, or when it has
 * no violation. */
static const char *learn_rule(struct shrink_scan_case *scan_case,
                              const struct scan_cli_replay_request *request)
{
    struct shrink_outcome outcome = {NULL, false};
    if (shrink_replay_scan_case(scan_case, request->choices, request->choice_count, &outcome) !=
        SHRINK_STATUS_OK) {
        scan_cli_diagnose("The case cannot run\n");
        return NULL;
    }
    if (outcome.choices_exhausted) {
        scan_cli_diagnose("The choice sequence is too short for the case\n");
        return NULL;
    }
    if (outcome.violation_rule == NULL) {
        scan_cli_diagnose("The case has no violation to shorten\n");
        return NULL;
    }
    return outcome.violation_rule;
}

/* Replays the case with the shortened sequence and writes its scan_result record to standard
 * output. */
static bool write_shortened_record(const struct scan_cli_replay_request *request,
                                   const uint32_t *shortened, size_t shortened_count, bool retry,
                                   bool preload)
{
    struct scan_replay_result result = {0};
    const enum scan_status status =
        scan_replay_case(request->target, &request->config, request->fault_model,
                         request->cut_index, shortened, shortened_count, &result);
    if (status != SCAN_STATUS_OK) {
        scan_cli_diagnose("The shortened sequence cannot be replayed (status=%d)\n", status);
        return false;
    }
    const struct scan_record record = {
        .library = request->target->name,
        .workload_seed = request->config.workload_seed,
        .cut_operation_index = request->cut_index,
        .fault_model = request->fault_model,
        .choice_sequence = shortened,
        .choice_count = shortened_count,
        .violation_rule = result.violation_rule,
        .details = result.details,
        .retry = retry,
        .preload = preload,
        .resident_keys = request->config.resident_keys,
    };
    if (scan_record_write(stdout, &record) != SCAN_STATUS_OK || fflush(stdout) != 0) {
        scan_cli_diagnose("The record cannot be written\n");
        return false;
    }
    return true;
}

/* Shortens the sequence of `request` and writes the record of the shortened case. */
static bool shorten_case(const struct scan_cli_replay_request *request, bool retry, bool preload)
{
    struct shrink_scan_case scan_case = {.target = request->target,
                                         .config = &request->config,
                                         .fault_model = request->fault_model,
                                         .cut_operation_index = request->cut_index};
    const char *rule = learn_rule(&scan_case, request);
    if (rule == NULL) {
        return false;
    }
    uint32_t *shortened = NULL;
    if (request->choice_count > 0U) {
        shortened = malloc(request->choice_count * sizeof(*shortened));
        if (shortened == NULL) {
            scan_cli_diagnose("Out of memory\n");
            return false;
        }
    }
    size_t shortened_count = 0U;
    uint64_t replay_count = 0U;
    const enum shrink_status status =
        shrink_choice_sequence(shrink_replay_scan_case, &scan_case, rule, request->choices,
                               request->choice_count, shortened, &shortened_count, &replay_count);
    bool written = false;
    if (status == SHRINK_STATUS_OK) {
        scan_cli_diagnose("Shortened %zu choices to %zu in %" PRIu64 " replays\n",
                          request->choice_count, shortened_count, replay_count);
        written = write_shortened_record(request, shortened, shortened_count, retry, preload);
    } else {
        scan_cli_diagnose("The sequence cannot be shortened (status=%d)\n", status);
    }
    free(shortened);
    return written;
}

int main(int argc, char **argv)
{
    if (argc < 7) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <seed> "
                          "<clean_cut|torn_program|torn_erase|weak_sector> <cut index> "
                          "<choices, comma-separated, empty for none, or @file holding them> "
                          "[retry] [preload] [pre-programming-nor] [resident-keys]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;
    bool resident = false;
    if (!scan_cli_parse_resident_campaign_options(7, argc, argv, &retry, &preload, &pre_programming,
                                                  &resident)) {
        scan_cli_diagnose("Invalid optional word: expected retry, preload, pre-programming-nor or "
                          "resident-keys (which needs preload), each at most once\n");
        return EXIT_FAILURE;
    }
    struct scan_cli_replay_request request = {0};
    if (!scan_cli_parse_replay_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    request.config.retry_interrupted_update = retry;
    request.config.preload_before_update = preload;
    request.config.erase_starts_with_pre_program = pre_programming;
    request.config.resident_keys = resident;
    const bool written = shorten_case(&request, retry, preload);
    free(request.choices);
    return written ? EXIT_SUCCESS : EXIT_FAILURE;
}
