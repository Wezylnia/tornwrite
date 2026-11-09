# The cross-library comparison: the measures of the comparison, computed from the storage libraries
# through their scan targets, and the comparison_* JSON Lines records.
flash_durability_add_module(comparison
    SOURCES src/capacity.c src/cut_position.c src/endurance.c src/endurance_model.c src/endurance_record.c
            src/flashkv_bound.c src/flashkv_bound_record.c
            src/measured_run.c src/progress_oracle.c src/progress_oracle_record.c
            src/progress_record.c src/record.c src/recovery.c src/report.c
            src/session.c src/statistics.c
    DEPENDS choice flashkv flashsim jsonl kvapi oracle refmodel scan workload
)
