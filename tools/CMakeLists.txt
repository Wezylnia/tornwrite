# Command-line programs built on the harness.
add_library(scan_cli STATIC scan_cli.c)
target_include_directories(scan_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(scan_cli PUBLIC scan littlefs_scan_target flashdb_scan_target spiffs_scan_target
    flashkv_scan_target zephyr_nvs_scan_target)
flash_durability_enable_warnings(scan_cli)

add_executable(run_scan run_scan.c)
target_link_libraries(run_scan PRIVATE scan_cli)
flash_durability_enable_warnings(run_scan)

add_executable(replay_scan replay_scan.c)
target_link_libraries(replay_scan PRIVATE scan_cli)
flash_durability_enable_warnings(replay_scan)

add_executable(run_exploration run_exploration.c)
target_link_libraries(run_exploration PRIVATE scan_cli explore)
flash_durability_enable_warnings(run_exploration)

add_executable(replay_exploration replay_exploration.c)
target_link_libraries(replay_exploration PRIVATE scan_cli explore)
flash_durability_enable_warnings(replay_exploration)

add_executable(sample_cuts sample_cuts.c)
target_link_libraries(sample_cuts PRIVATE scan_cli explore)
flash_durability_enable_warnings(sample_cuts)
