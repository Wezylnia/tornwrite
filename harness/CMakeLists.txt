# Host-side test harness: flash simulator, choice drivers, reference model, workload, oracle and
# scanner. Modules are listed so that every module follows the modules it depends on.
add_subdirectory(jsonl)
add_subdirectory(choice)
add_subdirectory(flashsim)
add_subdirectory(kvapi)
add_subdirectory(refmodel)
add_subdirectory(workload)
add_subdirectory(oracle)
add_subdirectory(scan)
add_subdirectory(comparison)
add_subdirectory(explore)
add_subdirectory(shrink)
