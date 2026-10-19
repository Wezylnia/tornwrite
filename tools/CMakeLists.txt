# Command-line programs built on the harness.
add_executable(run_scan run_scan.c)
target_link_libraries(run_scan PRIVATE scan littlefs_scan_target flashdb_scan_target spiffs_scan_target)
flash_durability_enable_warnings(run_scan)
