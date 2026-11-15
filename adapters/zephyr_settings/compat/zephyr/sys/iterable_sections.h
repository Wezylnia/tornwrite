#ifndef ZEPHYR_SETTINGS_COMPAT_ZEPHYR_SYS_ITERABLE_SECTIONS_H
#define ZEPHYR_SETTINGS_COMPAT_ZEPHYR_SYS_ITERABLE_SECTIONS_H

/* The section walk of Zephyr's <zephyr/sys/iterable_sections.h> that the settings subsystem uses
 * for its static handlers. The host build has no linker sections, and the adapter defines no static
 * handler, so the walk visits no entry. */

#define STRUCT_SECTION_FOREACH(type, name) for (struct type *name = NULL; name != NULL; name = NULL)

#endif
