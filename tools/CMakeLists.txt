# Command-line programs built on the harness.
add_library(scan_cli STATIC scan_cli.c scan_cli_trace.c)
target_include_directories(scan_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(scan_cli PUBLIC scan explore littlefs_scan_target flashdb_scan_target spiffs_scan_target
    flashkv_scan_target zephyr_nvs_scan_target zephyr_settings_scan_target zms_scan_target esp_idf_nvs_scan_target
    levelx_scan_target easyflash_scan_target)
flash_durability_enable_warnings(scan_cli)

add_executable(run_scan run_scan.c)
target_link_libraries(run_scan PRIVATE scan_cli)
flash_durability_enable_warnings(run_scan)

add_executable(run_nested_sweep run_nested_sweep.c)
target_link_libraries(run_nested_sweep PRIVATE scan_cli)
flash_durability_enable_warnings(run_nested_sweep)

add_executable(replay_scan replay_scan.c)
target_link_libraries(replay_scan PRIVATE scan_cli)
flash_durability_enable_warnings(replay_scan)

add_executable(run_exploration run_exploration.c)
target_link_libraries(run_exploration PRIVATE scan_cli explore)
flash_durability_enable_warnings(run_exploration)

add_executable(find_preload_plan find_preload_plan.c)
target_link_libraries(find_preload_plan PRIVATE scan_cli)
flash_durability_enable_warnings(find_preload_plan)

add_executable(replay_exploration replay_exploration.c)
target_link_libraries(replay_exploration PRIVATE scan_cli explore)
flash_durability_enable_warnings(replay_exploration)

add_executable(check_double_reads check_double_reads.c)
target_link_libraries(check_double_reads PRIVATE scan_cli double_read_scan)
flash_durability_enable_warnings(check_double_reads)

add_executable(explore_double_reads explore_double_reads.c)
target_link_libraries(explore_double_reads PRIVATE scan_cli double_read_scan)
flash_durability_enable_warnings(explore_double_reads)

add_executable(run_degradation run_degradation.c)
target_link_libraries(run_degradation PRIVATE scan_cli)
flash_durability_enable_warnings(run_degradation)

add_executable(run_maintenance run_maintenance.c)
target_link_libraries(run_maintenance PRIVATE maintenance scan_cli)
flash_durability_enable_warnings(run_maintenance)

add_executable(replay_maintenance replay_maintenance.c)
target_link_libraries(replay_maintenance PRIVATE maintenance scan_cli)
flash_durability_enable_warnings(replay_maintenance)

add_executable(sample_cuts sample_cuts.c)
target_link_libraries(sample_cuts PRIVATE scan_cli explore)
flash_durability_enable_warnings(sample_cuts)


add_executable(sample_workload_cuts sample_workload_cuts.c)
target_link_libraries(sample_workload_cuts PRIVATE scan_cli)
flash_durability_enable_warnings(sample_workload_cuts)

add_executable(replay_trace replay_trace.c)
target_link_libraries(replay_trace PRIVATE scan_cli flashsim)
flash_durability_enable_warnings(replay_trace)

add_executable(shrink_choices shrink_choices.c)
target_link_libraries(shrink_choices PRIVATE scan_cli shrink)
flash_durability_enable_warnings(shrink_choices)


add_executable(run_comparison run_comparison.c)
target_link_libraries(run_comparison PRIVATE comparison comparison_libraries scan_cli)
flash_durability_enable_warnings(run_comparison)

add_executable(run_endurance run_endurance.c)
target_link_libraries(run_endurance PRIVATE comparison scan_cli)
flash_durability_enable_warnings(run_endurance)

add_executable(measure_recovery_progress measure_recovery_progress.c)
target_link_libraries(measure_recovery_progress PRIVATE comparison scan_cli)
flash_durability_enable_warnings(measure_recovery_progress)

add_executable(trace_recovery_progress trace_recovery_progress.c)
target_link_libraries(trace_recovery_progress PRIVATE comparison scan_cli)
flash_durability_enable_warnings(trace_recovery_progress)

# The heap of one library run of the comparison: the allocation counters of scripts/footprint/heap_wrap.c, which
# the program links through the --wrap option of the linker.
add_library(footprint_heap_wrap STATIC ${PROJECT_SOURCE_DIR}/scripts/footprint/heap_wrap.c)
target_include_directories(footprint_heap_wrap PUBLIC ${PROJECT_SOURCE_DIR}/scripts/footprint)
flash_durability_enable_warnings(footprint_heap_wrap)

add_executable(measure_heap measure_heap.c)
target_link_libraries(measure_heap PRIVATE comparison scan_cli footprint_heap_wrap)
target_link_options(measure_heap PRIVATE -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc
    -Wl,--wrap=free -Wl,--wrap=_Znwm -Wl,--wrap=_Znam -Wl,--wrap=_ZdlPv -Wl,--wrap=_ZdaPv
    -Wl,--wrap=_ZnwmRKSt9nothrow_t -Wl,--wrap=_ZnamRKSt9nothrow_t -Wl,--wrap=_ZdlPvm -Wl,--wrap=_ZdaPvm)
flash_durability_enable_warnings(measure_heap)

add_library(comparison_libraries STATIC comparison_libraries.c)
target_include_directories(comparison_libraries PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comparison_libraries PUBLIC scan littlefs_scan_target flashdb_scan_target
    spiffs_scan_target flashkv_scan_target zephyr_nvs_scan_target zms_scan_target
    esp_idf_nvs_scan_target flashkv)
flash_durability_enable_warnings(comparison_libraries)
