#include "open_image_fuzz.h"

#include <stdlib.h>

#include "open_image_run.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    struct open_image_outcome outcome;

    open_image_run(data, size, &outcome);
    if (open_image_put_is_lost(&outcome)) {
        abort();
    }
    return 0;
}
