#include <inttypes.h>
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

/* Prints the bytes that a replay read at its cut, on one line: the address, the length and the
 * stored values in hexadecimal. Returns false when the output fails. */
static bool print_range_bytes(const struct scan_replay_byte_range *range)
{
    if (printf("bytes_at_cut address_bytes=%" PRIu64 " length_bytes=%" PRIu64 " hex=",
               range->address_bytes, range->length_bytes) < 0) {
        return false;
    }
    for (uint64_t index = 0U; index < range->length_bytes; ++index) {
        if (printf("%02x", range->bytes_out[index]) < 0) {
            return false;
        }
    }
    return printf("\n") >= 0;
}

/* Replays the case of `request`. With a trace path, the replay runs on the traced target, and the
 * flash operations of the case are written to the file after a replay that ran. With a range, the
 * replay reads the range at its cut, as scan_replay_case_with_range does. */
static enum scan_status replay_case(const struct scan_cli_replay_request *request,
                                    const char *trace_path, struct scan_replay_byte_range *range,
                                    struct scan_replay_result *result_out)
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
    enum scan_status status = scan_replay_case_with_range(
        target, &request->config, request->fault_model, request->cut_index, request->choices,
        request->choice_count, range, result_out);
    if (trace != NULL) {
        if (status == SCAN_STATUS_OK && !write_trace_file(trace, trace_path)) {
            status = SCAN_STATUS_IO_ERROR;
        }
        scan_cli_trace_end(trace);
    }
    return status;
}

/* Allocates the buffer of `range` for the bytes of `byte_range`, and sets its address and length.
 * Returns false when the buffer cannot be allocated. */
static bool prepare_range(const struct scan_cli_byte_range *byte_range,
                          struct scan_replay_byte_range *range)
{
    range->address_bytes = byte_range->address_bytes;
    range->length_bytes = byte_range->length_bytes;
    range->bytes_out = malloc((size_t)byte_range->length_bytes);
    return range->bytes_out != NULL;
}

/* Prints the bytes of `range` when a range was given, then the result of the replay on one line.
 * Returns false when the output fails. */
static bool print_replay_output(const struct scan_replay_result *result,
                                const struct scan_replay_byte_range *range)
{
    if (range != NULL && !print_range_bytes(range)) {
        return false;
    }
    const int printed =
        printf("cut_triggered=%d violation_rule=%s details=%s choices_exhausted=%d\n",
               result->cut_triggered ? 1 : 0,
               result->violation_rule != NULL ? result->violation_rule : "none", result->details,
               result->choices_exhausted ? 1 : 0);
    return printed >= 0;
}

int main(int argc, char **argv)
{
    if (argc < 7) {
        scan_cli_diagnose(
            "Usage: %s <library> <geometry> <seed> "
            "<clean_cut|torn_program|torn_erase|weak_sector> <cut index> "
            "<choices, comma-separated, empty for none, or @file holding them> "
            "[retry] [preload] [pre-programming-nor] [resident-keys] [units] [collection] "
            "[bytes <address> <length>] [trace <file>]\n",
            argv[0]);
        return EXIT_FAILURE;
    }
    struct scan_cli_campaign_words words = {0};
    const char *trace_path = NULL;
    if (!scan_cli_parse_replay_campaign_options(7, argc, argv, &words, &trace_path)) {
        scan_cli_diagnose("Invalid optional word: expected retry, preload, pre-programming-nor, "
                          "resident-keys, units, collection, bytes <address> <length> or "
                          "trace <file>, each at most once\n");
        return EXIT_FAILURE;
    }
    struct scan_cli_replay_request request = {0};
    if (!scan_cli_parse_replay_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    scan_cli_apply_campaign_words(&words, &request.config);
    struct scan_replay_byte_range range = {0};
    struct scan_replay_byte_range *range_out = NULL;
    if (words.byte_range.given) {
        if (!prepare_range(&words.byte_range, &range)) {
            scan_cli_diagnose("Could not allocate the bytes of the range\n");
            free(request.choices);
            return EXIT_FAILURE;
        }
        range_out = &range;
    }
    struct scan_replay_result result = {0};
    const enum scan_status status = replay_case(&request, trace_path, range_out, &result);
    free(request.choices);
    const bool printed = status == SCAN_STATUS_OK && print_replay_output(&result, range_out);
    free(range.bytes_out);
    if (status != SCAN_STATUS_OK) {
        scan_cli_diagnose("Replay failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    return printed ? EXIT_SUCCESS : EXIT_FAILURE;
}
