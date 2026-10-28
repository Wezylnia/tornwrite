#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"
#include "scan_cli_trace.h"

/* Writes the trace of `trace` to the file at `path`. A diagnostic names the failure. */
static bool write_trace_file(const struct scan_cli_trace *trace, const char *path)
{
    FILE *output = fopen(path, "wb");
    if (output == NULL) {
        perror("Could not open the trace file");
        return false;
    }
    const enum scan_cli_trace_status status = scan_cli_trace_write(trace, output);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != SCAN_CLI_TRACE_STATUS_OK || flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Could not write the trace file (status=%d, flush=%d, close=%d)\n",
                          status, flush_status, close_status);
        return false;
    }
    return true;
}

/* Replays the case of `request`. With a trace path, the replay runs on the traced target, and the
 * flash operations of the case are written to the file after a replay that ran. */
static enum scan_status replay_case(const struct scan_cli_replay_request *request,
                                    const char *trace_path, struct scan_replay_result *result_out)
{
    struct scan_cli_trace *trace = NULL;
    const struct scan_target *target = request->target;
    if (trace_path != NULL) {
        if (scan_cli_trace_begin(request->target, &trace) != SCAN_CLI_TRACE_STATUS_OK) {
            scan_cli_diagnose("Could not start the trace\n");
            return SCAN_STATUS_NO_MEMORY;
        }
        target = scan_cli_trace_target(trace);
    }
    enum scan_status status =
        scan_replay_case(target, &request->config, request->fault_model, request->cut_index,
                         request->choices, request->choice_count, result_out);
    if (trace != NULL) {
        if (status == SCAN_STATUS_OK && !write_trace_file(trace, trace_path)) {
            status = SCAN_STATUS_IO_ERROR;
        }
        scan_cli_trace_end(trace);
    }
    return status;
}

int main(int argc, char **argv)
{
    if (argc < 7) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <seed> "
                          "<clean_cut|torn_program|torn_erase|weak_sector> <cut index> "
                          "<choices, comma-separated, empty for none, or @file holding them> "
                          "[retry] [preload] [pre-programming-nor] [resident-keys] [trace <file>]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;
    bool resident = false;
    const char *trace_path = NULL;
    if (!scan_cli_parse_resident_traced_campaign_options(7, argc, argv, &retry, &preload,
                                                         &trace_path, &pre_programming,
                                                         &resident)) {
        scan_cli_diagnose("Invalid optional word: expected retry, preload, pre-programming-nor or "
                          "trace <file>, each at most once\n");
        return EXIT_FAILURE;
    }
    struct scan_cli_replay_request request = {0};
    if (!scan_cli_parse_replay_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    request.config.retry_interrupted_update = retry;
    request.config.preload_before_update = preload;
    request.config.resident_keys = resident;
    request.config.erase_starts_with_pre_program = pre_programming;
    struct scan_replay_result result = {0};
    const enum scan_status status = replay_case(&request, trace_path, &result);
    free(request.choices);
    if (status != SCAN_STATUS_OK) {
        scan_cli_diagnose("Replay failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    const int printed =
        printf("cut_triggered=%d violation_rule=%s details=%s choices_exhausted=%d\n",
               result.cut_triggered ? 1 : 0,
               result.violation_rule != NULL ? result.violation_rule : "none", result.details,
               result.choices_exhausted ? 1 : 0);
    return printed < 0 ? EXIT_FAILURE : EXIT_SUCCESS;
}
