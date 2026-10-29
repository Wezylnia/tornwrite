#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sample_internal.h"

size_t maintenance_model_live_count(const struct ref_model *model)
{
    size_t live = 0U;
    const size_t known_count = ref_model_known_key_count(model);

    for (size_t index = 0U; index < known_count; ++index) {
        uint8_t key[WL_KEY_BYTES];
        size_t key_length = 0U;
        bool present = false;

        if (ref_model_key_at(model, index, key, sizeof(key), &key_length, &present) ==
                REF_STATUS_OK &&
            present) {
            ++live;
        }
    }
    return live;
}

static enum maintenance_status models_apply(struct ref_model *model,
                                            const struct maintenance_step *step)
{
    return step->kind == WL_OPERATION_PUT
               ? maintenance_model_put(model, step->key_id, step->generation)
               : maintenance_model_delete(model, step->key_id);
}

/* Applies the puts and deletes that the library accepted inside the transaction whose begin is
 * step `begin` and whose commit is step `commit`. */
static enum maintenance_status models_apply_transaction(struct ref_model *model,
                                                        const struct maintenance_step *steps,
                                                        size_t begin, size_t commit)
{
    enum maintenance_status status = MAINTENANCE_STATUS_OK;

    for (size_t index = begin + 1U; status == MAINTENANCE_STATUS_OK && index < commit; ++index) {
        if (steps[index].in_transaction && steps[index].accepted) {
            status = models_apply(model, &steps[index]);
        }
    }
    return status;
}

enum maintenance_status maintenance_models_after_steps(const struct maintenance_measure *measure,
                                                       uint32_t key_count, size_t end,
                                                       struct ref_model **model_out)
{
    size_t begin = 0U;
    enum maintenance_status status = maintenance_model_create_tracked(key_count, model_out);

    for (size_t index = 0U; status == MAINTENANCE_STATUS_OK && index < end; ++index) {
        const struct maintenance_step *step = &measure->steps[index];

        if (step->kind == WL_OPERATION_TRANSACTION_BEGIN) {
            begin = index;
        } else if ((step->kind == WL_OPERATION_PUT || step->kind == WL_OPERATION_DELETE) &&
                   step->accepted && !step->in_transaction) {
            status = models_apply(*model_out, step);
        } else if (step->kind == WL_OPERATION_TRANSACTION_COMMIT && step->accepted) {
            status = models_apply_transaction(*model_out, measure->steps, begin, index);
        }
    }
    if (status != MAINTENANCE_STATUS_OK) {
        ref_model_destroy(*model_out);
        *model_out = NULL;
    }
    return status;
}
