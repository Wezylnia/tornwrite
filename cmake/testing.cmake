# Builds one Unity test program from SOURCE and registers it with CTest under `name`.
# The executable takes the source file's base name; LIBRARIES lists the modules under test. The test
# runs in a directory of its own, so the file names that it writes do not collide with those of
# another test that runs at the same time.
function(flash_durability_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "SOURCE" "LIBRARIES")
    get_filename_component(executable ${ARG_SOURCE} NAME_WE)
    add_executable(${executable} ${ARG_SOURCE})
    target_link_libraries(${executable} PRIVATE ${ARG_LIBRARIES} unity)
    flash_durability_enable_warnings(${executable})
    add_test(NAME ${name} COMMAND ${executable})
    flash_durability_set_test_directory(${name})
endfunction()

# Builds one Unity test program from SOURCE and registers PARTS CTest entries of it, named
# <name>.<part>of<parts>. Each entry runs the program with its part and the part count, as
# test_partition.h reads them, so the entries run side by side and together run every test of the
# program.
function(flash_durability_add_test_parts name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "SOURCE;PARTS" "LIBRARIES")
    get_filename_component(executable ${ARG_SOURCE} NAME_WE)
    add_executable(${executable} ${ARG_SOURCE})
    target_link_libraries(${executable} PRIVATE ${ARG_LIBRARIES} unity)
    target_include_directories(${executable} PRIVATE ${PROJECT_SOURCE_DIR}/tests)
    flash_durability_enable_warnings(${executable})
    foreach(part RANGE 1 ${ARG_PARTS})
        set(part_name ${name}.${part}of${ARG_PARTS})
        add_test(NAME ${part_name} COMMAND ${executable} ${part} ${ARG_PARTS})
        flash_durability_set_test_directory(${part_name})
    endforeach()
endfunction()

# Gives a CTest entry a working directory of its own, which exists after configuration.
function(flash_durability_set_test_directory name)
    set(directory "${CMAKE_CURRENT_BINARY_DIR}/test-runs/${name}")
    file(MAKE_DIRECTORY "${directory}")
    set_tests_properties(${name} PROPERTIES WORKING_DIRECTORY "${directory}")
endfunction()
