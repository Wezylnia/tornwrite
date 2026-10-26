#ifndef FLASHKV_SRC_WORST_CASE_COST_H
#define FLASHKV_SRC_WORST_CASE_COST_H

#include "flashkv/flashkv.h"

/* The most flash work of the engine's calls on one geometry. */

/* Fills cost_out with the most flash work of a write, a close, an open that finds a valid anchor,
 * and an open on any flash content, on the geometry of port, which the engine accepts. */
void worst_case_cost_compute(const struct fkv_flash_port *port, struct fkv_worst_case *cost_out);

#endif
