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
