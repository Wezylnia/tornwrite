/* Traces one recovery progress measure: for one storage library, one seed of the standard
 * comparison workload, one cut position and one count of interrupted recoveries, it writes the
 * comparison_recovery_progress record to the file named by the fifth argument, and the flash
 * operations of the measure's two replays to the file named by the sixth, as flash_operation
 * records: first the replay that runs the reference recovery, then the replay that runs the
 * interrupted and the final recoveries. Each replay's device starts at operation index 1 with its
 * formatting and ends with its recoveries. The diagnostic lines that the library prints go to
 * standard output. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <comparison/comparison.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>

#include "scan_cli.h"

/* The measure that the arguments name. */
struct tool_request {
    const struct scan_target *target;
    const char *library_name;
    uint64_t seed;
    uint32_t cut_position;
    uint32_t interruption_count;
};

/* The stream that receives the flash operations, and whether a write to it failed. */
struct tool_trace {
    FILE *stream;
    bool failed;
};

/* Parses the library, the seed, the cut position and the count. A diagnostic names a refused word.
 */
static bool tool_parse(char **argv, struct tool_request *request_out)
{
    request_out->library_name = argv[1];
    request_out->target = scan_cli_find_target(argv[1]);
    if (request_out->target == NULL) {
        scan_cli_diagnose("Unknown library: %s\n", argv[1]);
        return false;
    }
    if (!scan_cli_parse_uint64(argv[2], &request_out->seed) ||
        !scan_cli_parse_uint32(argv[3], &request_out->cut_position) ||
        !scan_cli_parse_uint32(argv[4], &request_out->interruption_count)) {
        scan_cli_diagnose("The seed, the cut position and the count are unsigned integers\n");
        return false;
    }
    return true;
}

/* Writes one observed flash operation as a flash_operation record. After a failed write, the
 * operations that follow are not written. */
static void tool_write_operation(void *context, uint64_t operation_index,
                                 enum fsim_trace_operation operation, uint64_t address_bytes,
                                 uint64_t length_bytes, enum fsim_status status)
{
    struct tool_trace *trace = context;

    if (!trace->failed &&
        fsim_trace_write_flash_operation(trace->stream, operation_index, operation, address_bytes,
                                         length_bytes, (int32_t)status) != FSIM_STATUS_OK) {
        trace->failed = true;
    }
}

/* Measures the run of the seed without an observer, then the progress of the request with the
 * observer that writes `trace`, so that the trace holds the progress measure's replays only. */
static enum comparison_status tool_measure(const struct tool_request *request,
                                           struct tool_trace *trace,
                                           struct comparison_config *config_out,
                                           struct comparison_recovery_progress *progress_out)
{
    const struct comparison_library library = {.target = request->target};
    const struct comparison_library traced = {
        .target = request->target, .observer = tool_write_operation, .observer_context = trace};
    struct comparison_run run = {0};
    enum comparison_status status = comparison_standard_config(config_out, request->seed);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_measure_run(config_out, &library, &run);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_measure_recovery_progress(
            config_out, &traced, &run, request->cut_position, request->interruption_count,
            COMPARISON_PROGRESS_BUDGET_DIVISOR, progress_out);
    }
    comparison_run_destroy(&run);
    return status;
}

/* Writes the progress record to the file at `path`. A diagnostic names the failure. */
static bool tool_write_record(const char *path, const char *library_name,
                              const struct comparison_config *config,
                              const struct comparison_recovery_progress *progress)
{
    FILE *output = fopen(path, "wb");

    if (output == NULL) {
        scan_cli_diagnose("Could not open the records file: %s\n", path);
        return false;
    }
    const enum comparison_status status =
        comparison_write_recovery_progress_record(output, library_name, config, progress);
    const int close_status = fclose(output);
    if (status != COMPARISON_STATUS_OK || close_status != 0) {
        scan_cli_diagnose("Could not write the record (status=%d, close=%d)\n", (int)status,
                          close_status);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    struct tool_request request = {0};
    struct tool_trace trace = {0};
    struct comparison_config config = {0};
    struct comparison_recovery_progress progress = {0};

    if (argc != 7) {
        scan_cli_diagnose("Usage: %s <library> <seed> <cut position> <interruption count> "
                          "<records path> <trace path>\n",
                          argv[0]);
        return 2;
    }
    if (!tool_parse(argv, &request)) {
        return 2;
    }
    trace.stream = fopen(argv[6], "wb");
    if (trace.stream == NULL) {
        scan_cli_diagnose("Could not open the trace file: %s\n", argv[6]);
        return 1;
    }
    const enum comparison_status status = tool_measure(&request, &trace, &config, &progress);
    const int close_status = fclose(trace.stream);
    if (status != COMPARISON_STATUS_OK || trace.failed || close_status != 0) {
        scan_cli_diagnose("trace_recovery_progress failed (status=%d, trace %s, close=%d)\n",
                          (int)status, trace.failed ? "incomplete" : "complete", close_status);
        return 1;
    }
    return tool_write_record(argv[5], request.library_name, &config, &progress) ? 0 : 1;
}
