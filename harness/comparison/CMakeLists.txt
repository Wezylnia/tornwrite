# The cross-library comparison: its measures, computed from the storage libraries
# through their scan targets.
flash_durability_add_module(comparison
    SOURCES src/cut_position.c src/measured_run.c src/recovery.c src/session.c src/statistics.c
    DEPENDS choice flashsim kvapi scan workload
)
