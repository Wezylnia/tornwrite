#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <scan/scan.h>

#include "residency.h"

enum scan_status scan_residency_create(size_t sector_count, struct scan_residency *residency_out)
{
    if (residency_out == NULL || sector_count == 0U) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    uint8_t *marked = calloc(sector_count, sizeof(*marked));
    if (marked == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    residency_out->marked = marked;
    residency_out->sector_count = sector_count;
    return SCAN_STATUS_OK;
}

void scan_residency_destroy(struct scan_residency *residency)
{
    free(residency->marked);
    residency->marked = NULL;
    residency->sector_count = 0U;
}

enum scan_status scan_residency_mark(struct scan_residency *residency, size_t sector)
{
    if (sector >= residency->sector_count) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    residency->marked[sector] = 1U;
    return SCAN_STATUS_OK;
}

void scan_residency_clear(struct scan_residency *residency, size_t sector)
{
    if (sector < residency->sector_count) {
        residency->marked[sector] = 0U;
    }
}

bool scan_residency_is_marked(const struct scan_residency *residency, size_t sector)
{
    return sector < residency->sector_count && residency->marked[sector] != 0U;
}

bool scan_residency_needs_resident(const struct scan_residency *residency, size_t sector)
{
    return sector < residency->sector_count && !scan_residency_is_marked(residency, sector);
}
