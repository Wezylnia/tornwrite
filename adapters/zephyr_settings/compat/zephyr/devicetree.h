#ifndef ZEPHYR_SETTINGS_COMPAT_ZEPHYR_DEVICETREE_H
#define ZEPHYR_SETTINGS_COMPAT_ZEPHYR_DEVICETREE_H

/* The devicetree test of Zephyr's <zephyr/devicetree.h> that the settings subsystem makes for its
 * storage partition. The host build has no devicetree, so no node is chosen. */

#define DT_HAS_CHOSEN(node_identifier) 0

#endif
