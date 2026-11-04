#ifndef COMPARISON_LIBRARIES_H
#define COMPARISON_LIBRARIES_H

#include <stdint.h>

#include <scan/target.h>

/* One library of the cross-library comparison: its name, the function that returns its scan target,
 * and the number of keys its design holds, 0 when it declares none. */
struct comparison_library_entry {
    const char *name;
    const struct scan_target *(*target)(void);
    uint32_t key_limit;
};

/* Returns the entry named `name`, or NULL when no comparison library has that name. `name` is not
 * NULL. */
const struct comparison_library_entry *comparison_libraries_find(const char *name);

#endif
