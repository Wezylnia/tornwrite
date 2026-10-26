# The cross-library comparison: its measures, computed from the storage libraries
# through their scan targets, and the comparison_* JSON Lines records.
flash_durability_add_module(comparison
    SOURCES src/cut_position.c src/statistics.c
    DEPENDS kvapi
)
