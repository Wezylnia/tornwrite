# LevelX NOR flash manager over flashsim. This directory holds the flash driver that LevelX calls, the
# type names of its standalone mode, and the kvapi adapter; the library sources are compiled from the
# pinned submodule by the levelx_vendor target.
flash_durability_add_module(levelx_kv
    SOURCES src/flash_driver.c src/levelx_kv.c
    DEPENDS flashsim kvapi levelx_vendor
)
target_include_directories(levelx_kv PRIVATE src)

# Scan target: the only part of the LevelX adapter that knows the scanner.
flash_durability_add_module(levelx_scan_target
    SOURCES src/scan_target.c
    DEPENDS levelx_kv scan
)
