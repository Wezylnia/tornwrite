# Builds one Unity test program from SOURCE and registers it with CTest under `name`.
# The executable takes the source file's base name; LIBRARIES lists the modules under test.
function(flash_durability_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "SOURCE" "LIBRARIES")
    get_filename_component(executable ${ARG_SOURCE} NAME_WE)
    add_executable(${executable} ${ARG_SOURCE})
    target_link_libraries(${executable} PRIVATE ${ARG_LIBRARIES} unity)
    flash_durability_enable_warnings(${executable})
    add_test(NAME ${name} COMMAND ${executable})
endfunction()
