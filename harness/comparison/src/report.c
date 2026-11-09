#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <comparison/comparison.h>
#include <flashsim/board.h>

/* The name of the board whose timing and endurance the comparison uses. */
#define COMPARISON_STANDARD_BOARD "esp32-spi-nor"

/* The flash of the comparison: 16 sectors of 4096 bytes, programmed one byte at a time. */
#define COMPARISON_STANDARD_SECTOR_BYTES 4096U
#define COMPARISON_STANDARD_SECTOR_COUNT 16U

/* The comparison workload: 24 keys, 2000 operations and a cold restart every 50 operations. */
#define COMPARISON_STANDARD_KEY_COUNT        24U
#define COMPARISON_STANDARD_OPERATION_COUNT  2000U
#define COMPARISON_STANDARD_RESTART_INTERVAL 50U

enum comparison_status comparison_standard_config(struct comparison_config *config_out,
                                                  uint64_t seed)
{
    const struct fsim_board *board = NULL;

    if (config_out == NULL) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    board = fsim_board_find(COMPARISON_STANDARD_BOARD);
    if (board == NULL) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    memset(config_out, 0, sizeof(*config_out));
    config_out->geometry =
        (struct fsim_geometry){.sector_size_bytes = COMPARISON_STANDARD_SECTOR_BYTES,
                               .sector_count = COMPARISON_STANDARD_SECTOR_COUNT,
                               .read_unit_bytes = 1U,
                               .program_unit_bytes = 1U};
    config_out->profile = fsim_profile_generic_nor;
    config_out->profile.program_page_bytes = 0U;
    config_out->profile.endurance_erases = board->profile.endurance_erases;
    config_out->timing = board->timing;
    config_out->workload_seed = seed;
    config_out->key_count = COMPARISON_STANDARD_KEY_COUNT;
    config_out->operation_count = COMPARISON_STANDARD_OPERATION_COUNT;
    config_out->restart_interval = COMPARISON_STANDARD_RESTART_INTERVAL;
    return COMPARISON_STATUS_OK;
}

/* Writes the run record, one step record per step, and the wear record of the run. */
static enum comparison_status comparison_write_run_records(FILE *stream, const char *library_name,
                                                           const struct comparison_config *config,
                                                           const struct comparison_run *run)
{
    enum comparison_status status = comparison_write_run_record(stream, library_name, config, run);

    for (size_t step = 0U; status == COMPARISON_STATUS_OK && step < run->step_count; ++step) {
        status =
            comparison_write_step_record(stream, library_name, config, step, &run->steps[step]);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_wear_record(stream, library_name, config, &run->wear);
    }
    return status;
}

/* Measures the recovery of every cut position and writes one recovery record for each. */
static enum comparison_status comparison_write_cut_records(FILE *stream, const char *library_name,
                                                           const struct comparison_config *config,
                                                           const struct comparison_library *library,
                                                           const struct comparison_run *run,
                                                           struct comparison_recovery *recoveries)
{
    enum comparison_status status = COMPARISON_STATUS_OK;

    for (uint32_t position = 1U;
         status == COMPARISON_STATUS_OK && position <= COMPARISON_CUT_POSITION_COUNT; ++position) {
        struct comparison_recovery *recovery = &recoveries[position - 1U];

        status = comparison_measure_recovery(config, library, run, position, recovery);
        if (status == COMPARISON_STATUS_OK) {
            status = comparison_write_recovery_record(stream, library_name, config, recovery);
        }
    }
    return status;
}

/* Writes the four rows of the flashkv bound of the run, from the engine on `port`. */
static enum comparison_status
comparison_write_bound_records(FILE *stream, const char *library_name,
                               const struct comparison_config *config,
                               const struct fkv_flash_port *port, const struct comparison_run *run,
                               const struct comparison_recovery *recoveries)
{
    struct comparison_flashkv_bound bound = {0};
    enum comparison_status status = comparison_flashkv_bound_compute(
        port, run, recoveries, COMPARISON_CUT_POSITION_COUNT, &config->timing, &bound);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_flashkv_bound_record(stream, library_name, config, "write",
                                                       &bound.write);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_flashkv_bound_record(stream, library_name, config, "close",
                                                       &bound.close);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_flashkv_bound_record(stream, library_name, config, "open",
                                                       &bound.open);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_flashkv_bound_record(stream, library_name, config,
                                                       "open_any_content", &bound.open_any_content);
    }
    return status;
}

enum comparison_status comparison_write_seed_records(FILE *stream, const char *library_name,
                                                     const struct comparison_library *library,
                                                     const struct comparison_config *config,
                                                     const struct fkv_flash_port *port)
{
    struct comparison_run run = {0};
    struct comparison_recovery recoveries[COMPARISON_CUT_POSITION_COUNT] = {0};
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (stream == NULL || library_name == NULL || library == NULL || config == NULL) {
        return status;
    }
    status = comparison_measure_run(config, library, &run);
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_run_records(stream, library_name, config, &run);
    }
    if (status == COMPARISON_STATUS_OK) {
        status =
            comparison_write_cut_records(stream, library_name, config, library, &run, recoveries);
    }
    if (status == COMPARISON_STATUS_OK && port != NULL) {
        status =
            comparison_write_bound_records(stream, library_name, config, port, &run, recoveries);
    }
    comparison_run_destroy(&run);
    return status;
}

/* The counts of interrupted recoveries that the progress records measure at each cut position. */
static const uint32_t comparison_progress_counts[] = {1U, 2U, 4U, 8U};

/* Measures and writes the progress records of one cut position, one per count. */
static enum comparison_status comparison_write_position_progress(
    FILE *stream, const char *library_name, const struct comparison_library *library,
    const struct comparison_config *config, const struct comparison_run *run, uint32_t position,
    uint32_t budget_divisor)
{
    enum comparison_status status = COMPARISON_STATUS_OK;
    const size_t count_total =
        sizeof(comparison_progress_counts) / sizeof(comparison_progress_counts[0]);

    for (size_t index = 0U; status == COMPARISON_STATUS_OK && index < count_total; ++index) {
        struct comparison_recovery_progress progress = {0};

        status = comparison_measure_recovery_progress(config, library, run, position,
                                                      comparison_progress_counts[index],
                                                      budget_divisor, &progress);
        if (status == COMPARISON_STATUS_OK) {
            status =
                comparison_write_recovery_progress_record(stream, library_name, config, &progress);
        }
        if (status == COMPARISON_STATUS_OK) {
            status =
                comparison_write_progress_oracle_record(stream, library_name, config, &progress);
        }
    }
    return status;
}

enum comparison_status comparison_write_progress_records(FILE *stream, const char *library_name,
                                                         const struct comparison_library *library,
                                                         const struct comparison_config *config,
                                                         uint32_t budget_divisor)
{
    struct comparison_run run = {0};
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (stream == NULL || library_name == NULL || library == NULL || config == NULL) {
        return status;
    }
    status = comparison_measure_run(config, library, &run);
    for (uint32_t position = 1U;
         status == COMPARISON_STATUS_OK && position <= COMPARISON_CUT_POSITION_COUNT; ++position) {
        status = comparison_write_position_progress(stream, library_name, library, config, &run,
                                                    position, budget_divisor);
    }
    comparison_run_destroy(&run);
    return status;
}
