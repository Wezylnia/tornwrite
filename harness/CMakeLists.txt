# Host-side test harness: flash simulator, choice drivers, double-read checker, call stack capture,
# reference model, workload, oracle and scanner. Modules are listed so that every module follows the
# modules it depends on.
add_subdirectory(jsonl)
add_subdirectory(choice)
add_subdirectory(flashsim)
add_subdirectory(double_read)
add_subdirectory(call_stack)
add_subdirectory(kvapi)
add_subdirectory(refmodel)
add_subdirectory(workload)
add_subdirectory(oracle)
add_subdirectory(scan)
add_subdirectory(comparison)
add_subdirectory(maintenance)
add_subdirectory(explore)
add_subdirectory(double_read_scan)
add_subdirectory(shrink)
