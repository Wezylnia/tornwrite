# Binds a flashsim device to the engine's flash port and exposes the engine through kvapi. The engine
# itself does not know flashsim.
flash_durability_add_module(flashkv_kv
    SOURCES src/flashkv_port.c src/flashkv_kv.c
    DEPENDS flashsim kvapi flashkv
)

flash_durability_add_module(flashkv_scan_target
    SOURCES src/scan_target.c
    DEPENDS flashkv_kv scan
)
