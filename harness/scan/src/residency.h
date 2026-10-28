#ifndef SCAN_RESIDENCY_H
#define SCAN_RESIDENCY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <scan/scan.h>

/* The residency marks of one preloaded case. A sector is marked while a resident key of the case
 * is known to lie in it: the mark is set when a resident is put into the sector, and it is cleared
 * when the sector is erased. Residents are never rewritten, so a marked sector keeps its resident
 * until its erase. */
struct scan_residency {
    /* One byte per sector, nonzero when the sector is marked. NULL for an empty residency. */
    uint8_t *marked;
    size_t sector_count;
};

/* Creates a residency of `sector_count` sectors with no mark set. Returns INVALID_ARGUMENT for
 * zero sectors, and NO_MEMORY when the marks cannot be allocated. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_residency_create(size_t sector_count,
                                                               struct scan_residency *residency_out);

/* Frees the marks of `residency`, which may be empty. */
void scan_residency_destroy(struct scan_residency *residency);

/* Sets the mark of `sector`. Returns INVALID_ARGUMENT when `sector` is not a sector of the
 * residency, and then changes nothing. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_residency_mark(struct scan_residency *residency,
                                                             size_t sector);

/* Clears the mark of `sector` when the sector is erased. A sector outside the residency is
 * ignored. */
void scan_residency_clear(struct scan_residency *residency, size_t sector);

/* Returns true when `sector` is a sector of the residency and it is marked. */
bool scan_residency_is_marked(const struct scan_residency *residency, size_t sector);

/* Returns true when a filler put whose first program lies in `sector` must put a resident there:
 * the sector is a sector of the residency and it is not marked. */
bool scan_residency_needs_resident(const struct scan_residency *residency, size_t sector);

#endif
