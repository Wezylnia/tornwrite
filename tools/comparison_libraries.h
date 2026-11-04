#ifndef COMPARISON_LIBRARIES_H
#define COMPARISON_LIBRARIES_H

#include <stdint.h>

#include <scan/target.h>

/* One library of the cross-library comparison: its name and the function that returns its scan
 * target. The target declares the number of keys that the library's design holds. */
struct comparison_library_entry {
    const char *name;
    const struct scan_target *(*target)(void);
};

/* Returns the entry named `name`, or NULL when no comparison library has that name. `name` is not
 * NULL. */
const struct comparison_library_entry *comparison_libraries_find(const char *name);

/* Returns the key limit that the library declares, which is the key_limit of its scan target, or 0
 * when it declares none. `entry` is not NULL. */
uint32_t comparison_libraries_key_limit(const struct comparison_library_entry *entry);

#endif
