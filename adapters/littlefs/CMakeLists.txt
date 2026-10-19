flash_durability_add_module(littlefs_kv
    SOURCES src/littlefs_kv.c
    DEPENDS flashsim kvapi littlefs_vendor
)
