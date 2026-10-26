#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <comparison/comparison.h>
#include <flashkv/flash_port.h>
#include <flashkv/flashkv.h>

/* Converts the engine's cost of one operation to the flash work of the comparison. */
static struct comparison_flash_work comparison_bound_work(const struct fkv_operation_cost *cost)
{
    struct comparison_flash_work work = {0};

    work.erase_count = cost->erase_count;
    work.program_count = cost->program_count;
    work.program_bytes = cost->program_bytes;
    work.read_count = cost->read_count;
    work.read_bytes = cost->read_bytes;
    return work;
}

/* Keeps the largest value of each field of `work` in `largest`. */
static void comparison_keep_largest(struct comparison_flash_work *largest,
                                    const struct comparison_flash_work *work)
{
    largest->erase_count =
        work->erase_count > largest->erase_count ? work->erase_count : largest->erase_count;
    largest->program_count =
        work->program_count > largest->program_count ? work->program_count : largest->program_count;
    largest->program_bytes =
        work->program_bytes > largest->program_bytes ? work->program_bytes : largest->program_bytes;
    largest->read_count =
        work->read_count > largest->read_count ? work->read_count : largest->read_count;
    largest->read_bytes =
        work->read_bytes > largest->read_bytes ? work->read_bytes : largest->read_bytes;
}

/* Fills the row of an operation kind that the adapter runs, with the observed worst work. */
static void comparison_run_row(struct comparison_bound_row *row,
                               const struct fkv_operation_cost *cost,
                               const struct comparison_flash_work *observed)
{
    row->bound = comparison_bound_work(cost);
    row->observed_run = true;
    row->observed_worst = *observed;
}

/* Fills the row of the open that follows any content: the worst mount of the recovered cuts. */
static void comparison_recovery_row(struct comparison_bound_row *row,
                                    const struct fkv_operation_cost *cost,
                                    const struct comparison_recovery *recoveries,
                                    size_t recovery_count)
{
    struct comparison_flash_work worst = {0};

    for (size_t index = 0U; index < recovery_count; ++index) {
        comparison_keep_largest(&worst, &recoveries[index].recovery_work.flash);
    }
    row->bound = comparison_bound_work(cost);
    row->observed_run = recovery_count > 0U;
    row->observed_worst = worst;
}

enum comparison_status
comparison_flashkv_bound_compute(const struct fkv_flash_port *port,
                                 const struct comparison_run *run,
                                 const struct comparison_recovery *recoveries,
                                 size_t recovery_count, struct comparison_flashkv_bound *bound_out)
{
    struct fkv_worst_case engine = {0};

    if (port == NULL || run == NULL || bound_out == NULL ||
        (recoveries == NULL && recovery_count > 0U)) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    if (fkv_worst_case_cost(port, &engine) != FKV_OK) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    comparison_run_row(&bound_out->write, &engine.write, &run->largest_put_work);
    bound_out->close.bound = comparison_bound_work(&engine.close);
    bound_out->close.observed_run = false;
    bound_out->close.observed_worst = (struct comparison_flash_work){0};
    comparison_run_row(&bound_out->open, &engine.open, &run->largest_restart_work);
    comparison_recovery_row(&bound_out->open_any_content, &engine.open_any_content, recoveries,
                            recovery_count);
    return COMPARISON_STATUS_OK;
}
