# Command-line programs built on the harness.
add_executable(run_littlefs_scan run_littlefs_scan.c)
target_link_libraries(run_littlefs_scan PRIVATE scan)
flash_durability_enable_warnings(run_littlefs_scan)
