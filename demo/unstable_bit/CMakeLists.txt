flash_durability_add_module(unstable_bit_compare
    SOURCES src/unstable_bit_compare.c
    DEPENDS scan flashdb_scan_target flashkv_scan_target
)

add_executable(unstable_bit_demo src/unstable_bit_demo.c)
target_link_libraries(unstable_bit_demo PRIVATE unstable_bit_compare)
flash_durability_enable_warnings(unstable_bit_demo)
