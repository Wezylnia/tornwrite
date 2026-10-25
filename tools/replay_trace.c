#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <flashsim/flashsim.h>
#include <flashsim/trace_replay.h>

#include "scan_cli.h"

/* Reads the three timing words: nanoseconds per read byte, per program byte and per erased
 * sector. */
static bool parse_timing(char **words, struct fsim_timing *timing_out)
{
    return scan_cli_parse_uint64(words[0], &timing_out->read_ns_per_byte) &&
           scan_cli_parse_uint64(words[1], &timing_out->program_ns_per_byte) &&
           scan_cli_parse_uint64(words[2], &timing_out->erase_ns_per_sector);
}

/* Replays the trace file at `path` on a device that has run no operation and writes the result
 * record to standard output. Writes a diagnostic and no record on failure. */
static bool replay_file(const struct scan_cli_device_spec *spec, const struct fsim_timing *timing,
                        const char *path)
{
    struct fsim_device *device = NULL;
    if (fsim_device_create(&spec->geometry, &spec->profile, &device) != FSIM_STATUS_OK ||
        fsim_device_set_timing(device, timing) != FSIM_STATUS_OK) {
        scan_cli_diagnose("Could not create the device\n");
        fsim_device_destroy(device);
        return false;
    }
    FILE *trace = fopen(path, "rb");
    if (trace == NULL) {
        perror("Could not open the trace file");
        fsim_device_destroy(device);
        return false;
    }
    struct fsim_trace_replay_summary summary = {0};
    const enum fsim_status status = fsim_trace_replay(device, trace, &summary);
    (void)fclose(trace); /* The trace was only read; a close failure cannot change the replay. */
    bool written = false;
    if (status != FSIM_STATUS_OK) {
        scan_cli_diagnose("Replay failed at record %" PRIu64 " (status=%d)\n", summary.record_count,
                          status);
    } else {
        written = fsim_trace_write_replay_result(stdout, device, &summary) == FSIM_STATUS_OK &&
                  fflush(stdout) == 0;
    }
    fsim_device_destroy(device);
    return written;
}

int main(int argc, char **argv)
{
    if (argc != 6) {
        scan_cli_diagnose("Usage: %s <geometry or board> <trace file> <read ns per byte> "
                          "<program ns per byte> <erase ns per sector>\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    struct scan_cli_device_spec spec = {0};
    struct fsim_timing timing = {0U, 0U, 0U};
    if (!scan_cli_find_device_spec(argv[1], &spec)) {
        scan_cli_diagnose("Unknown geometry or board: %s\n", argv[1]);
        return EXIT_FAILURE;
    }
    if (!parse_timing(&argv[3], &timing)) {
        scan_cli_diagnose("Invalid timing: %s %s %s\n", argv[3], argv[4], argv[5]);
        return EXIT_FAILURE;
    }
    return replay_file(&spec, &timing, argv[2]) ? EXIT_SUCCESS : EXIT_FAILURE;
}
